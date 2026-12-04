// A pipeline is an ordered list of components ("processing sequence").
#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "pipeline/Component.hpp"

namespace astro {

// Per-step state of the current / last run (readable from any thread while running)
enum class StepStatus : int { None = 0, Running = 1, Done = 2, Skipped = 3, Failed = 4 };

struct PipelineStep {
    std::unique_ptr<Component> component;
    bool enabled = true;
    bool keepFullInput = false;  // keep the full-resolution input (editor window open: detail preview)
};

// Full-resolution copy of the image (and mask) that entered a step
struct StepFullInput {
    ImagePtr image;
    ImagePtr mask;
    std::shared_ptr<FrameMeasures> measures;  // of image (its preview and detail crops share them)
};

class Pipeline {
public:
    std::vector<PipelineStep> steps;
    std::string outputDir;
    int memoryBudgetMB = 0;  // 0 = automatic
    // existing output files: "number" = add the run number (_0001, _0002 ...),
    // "ask" = the app asks before running (falls back to numbering), "overwrite"
    std::string outputMode = "number";
    std::string nextRunNaming;  // one-shot override for the next run ("number" / "overwrite")
    std::vector<std::string> plannedOutputs() const;   // names relative to the output folder
    std::vector<std::string> existingOutputs() const;  // planned outputs that already exist (would be overwritten)
    int nextRunNumber() const;                         // number used when numbering
    bool deferCalibration = true;  // apply dark/flat/cosmetic when frames are loaded
    ProcessContext context;  // state after the last run (used for previews)

    int addStep(const std::string& componentId, int insertAt = -1);  // returns index or -1
    bool removeStep(int index);
    bool moveStep(int from, int to);
    Component* step(int index);

    // Executes all enabled steps (or only the steps before `stopBefore`).
    // Throws ProcessError / CancelledError.
    // With stopBefore (editor "run up to here") nothing is saved (output steps are skipped), and
    // when the steps up to the stacking are unchanged since the last run, the stacked image of
    // that run is reused: only the processing of the single image is repeated.
    void run(Progress& progress, int stopBefore = -1);
    bool reuseStackedImage = true;
    // true if run(stopBefore) would reuse the stacked image of the last run
    bool canReuseStackedImage(int stopBefore) const;
    // Downscaled copy of the image that entered a step during the last run
    // (image stage only: after stacking / single image input). Used by the
    // step editors for live previews. Null if not available.
    ImagePtr stepInput(int index) const;
    ImagePtr stepInputMask(int index) const;              // downscaled mask, if a mask was active
    // true: the step works on each frame before stacking; its input is the first light frame
    bool stepInputIsFrame(int index) const;
    const StepFullInput* stepFullInput(int index) const;  // only for steps with keepFullInput
    int previewMaxDim = 1600;
    bool hasRun() const { return hasRun_; }
    StepStatus stepStatus(int index) const;

    std::string toJson() const;
    bool fromJson(const std::string& text, std::string& error);

    // Default sequence for step 1 (calibration)
    void loadDefaultCalibration();
    // Named presets: "calibration", "calibration_color", "stack_color", "develop_image", "finish_image"
    bool loadPreset(const std::string& name);

private:
    void setStatus(int index, StepStatus s);
    std::string signatureBefore(int index) const;  // steps [0, index) with their parameters
    // image at the start of the single-image stage of the last run (for the fast "run up to here")
    struct StageCache {
        ImagePtr image;
        int start = -1;  // index of the first step that worked on the single image
        std::string signature;
    } stageCache_;
    void runSteps(const std::vector<int>& active, Progress& progress);
    void keepInput(int index);
    void keepImageInput(int index, const Image& img, const ImagePtr& mask, bool frame);
    FrameRef* previewFrame();
    std::vector<ImagePtr> stepInputs_;
    std::vector<bool> stepIsFrame_;  // the input is the first light frame (per-frame step)
    std::vector<ImagePtr> stepMasks_;
    std::vector<StepFullInput> stepFull_;
    void applyTransform(Component* t, ProcessContext& ctx);
    bool hasRun_ = false;
    std::unique_ptr<std::atomic<int>[]> status_;
    int statusCount_ = 0;
};

}  // namespace astro
