// Processing component interface.
//
// Two kinds of components exist:
//   * Context   : works on the whole context (file input, master creation,
//                 registration, stacking, saving ...). run() is called once.
//   * Transform : works on one image. The executor applies it to every
//                 light frame (frame stage) or to the single result image
//                 (image stage, after stacking). Consecutive transforms are
//                 fused so each frame is loaded/stored only once.
// New features (debayer, background extraction, stretch, ...) are added by
// writing a new Component and registering it in Registry.cpp.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "pipeline/Context.hpp"
#include "pipeline/Param.hpp"
#include "i18n/I18n.hpp"

namespace astro {

enum class ComponentKind : int { Context = 0, Transform = 1 };

struct ComponentInfo {
    std::string id;          // stable identifier stored in pipeline files
    std::string name;        // UI name (Japanese)
    std::string category;    // UI grouping
    std::string description;
    ComponentKind kind = ComponentKind::Context;
    std::vector<ParamSpec> params;
    // works on a RAW Bayer mosaic as it is (calibration, カラー現像, masks ...). Other image
    // processes mix neighbouring pixels or colours, which on a mosaic are different colours:
    // they need the developed image (checkBayerInput)
    bool bayer = false;
};

class Component {
public:
    explicit Component(const ComponentInfo& info) : info_(&info) { params.reset(info.params); }
    virtual ~Component() = default;

    const ComponentInfo& info() const { return *info_; }
    ParamSet params;

    // Context components
    virtual void run(ProcessContext& /*ctx*/) {}

    // Transform components
    virtual void prepare(ProcessContext& /*ctx*/) {}
    virtual void apply(Image& /*img*/, ProcessContext& /*ctx*/) {}
    virtual void finish(ProcessContext& /*ctx*/) {}
    // Pixel-wise calibration transforms that may be applied later, when a frame
    // is loaded (avoids storing calibrated frames before registration).
    // apply() of such components must be thread-safe.
    virtual bool deferrable() const { return false; }
    // Mask operations (create / clear the selection mask) change ctx.mask instead of
    // the image; they are not blended and only work on the single image.
    virtual bool isMaskOperation() const { return false; }
    // Transforms that change the size / geometry of the image (crop, rotate): the editors show the
    // result as a whole (no before / after comparison of the same pixels, no detail crops).
    virtual bool changesGeometry() const { return false; }
    // Pixels around a region (full resolution) that the process needs to compute that region
    // exactly (blur radius, tile size ...). Used for the zoomed detail previews of the editors.
    virtual int contextMargin() const { return 64; }
    // Names (relative to the output folder, without run number) this component
    // writes; folders end with '/'. `lights`: light frame paths of the sequence.
    virtual void plannedOutputs(const std::vector<std::string>& /*lights*/, std::vector<std::string>& /*out*/) const {}
    // Pure tone mappings report their transfer function for the editors.
    // channel: 0 = master (RGB), 1/2/3 = R/G/B. out receives n samples of f(x), x = i/(n-1).
    virtual bool transferCurve(int /*channel*/, int /*n*/, float* /*out*/) const { return false; }
    // Same, for mappings that depend on the image (auto black point...). input may be null.
    virtual bool transferCurveFor(const Image* /*input*/, int channel, int n, float* out) const {
        return transferCurve(channel, n, out);
    }
    // A transform can disable itself in prepare() (e.g. no master flat)
    bool active = true;

private:
    const ComponentInfo* info_;
};

using ComponentFactory = std::function<std::unique_ptr<Component>(const ComponentInfo&)>;

class Registry {
public:
    struct Entry {
        ComponentInfo info;
        ComponentFactory factory;
    };

    static Registry& instance();
    void add(ComponentInfo info, ComponentFactory factory);
    const std::vector<std::unique_ptr<Entry>>& entries() const { return entries_; }
    const Entry* find(const std::string& id) const;
    std::unique_ptr<Component> create(const std::string& id) const;

private:
    std::vector<std::unique_ptr<Entry>> entries_;
};

template <class T>
void registerComponent(Registry& r, ComponentInfo info) {
    r.add(std::move(info), [](const ComponentInfo& i) { return std::unique_ptr<Component>(new T(i)); });
}

// Defined in the component source files
void registerInputComponents(Registry& r);
void registerMasterComponents(Registry& r);
void registerCalibrationComponents(Registry& r);
void registerOutputComponents(Registry& r);
void registerColorComponents(Registry& r);
void registerStackingComponents(Registry& r);
void registerToneComponents(Registry& r);
void registerMaskComponents(Registry& r);
void registerColorAdjustComponents(Registry& r);
void registerNoiseAdjustment(Registry& r);
void registerBackgroundComponents(Registry& r);
void registerStretchComponents(Registry& r);
void registerSharpenComponents(Registry& r);
void registerComposeComponents(Registry& r);
void registerDevelopComponents(Registry& r);
void registerGeometryComponents(Registry& r);
void registerBlendComponents(Registry& r);
void registerRepairComponents(Registry& r);
void registerChannelComponents(Registry& r);

// A process that needs the developed image, given a RAW Bayer mosaic: an error saying what to do
// (instead of a result whose colours are mixed up)
inline void checkBayerInput(const Component& c, const Image& img) {
    if (img.isCFA() && c.info().kind == ComponentKind::Transform && !c.info().bayer && !c.isMaskOperation())
        throw ProcessError(tr("「") + c.info().name +
                           tr("」は RAW（ベイヤー配列）のままでは使えません（隣り合う画素が別の色なので色が混ざります）。"
                           "先に「カラー現像」を入れてください"));
}

}  // namespace astro
