#include "pipeline/Component.hpp"

#include <mutex>

namespace astro {

Registry& Registry::instance() {
    static Registry reg;
    static std::once_flag once;
    std::call_once(once, [] {
        // Explicit registration (static initializers would be dropped by the
        // linker when the core is built as a static library).
        registerInputComponents(reg);
        registerMasterComponents(reg);
        registerCalibrationComponents(reg);
        registerStackingComponents(reg);
        registerColorComponents(reg);
        registerToneComponents(reg);
        registerBackgroundComponents(reg);
        registerStretchComponents(reg);
        registerColorAdjustComponents(reg);
        registerSharpenComponents(reg);
        registerComposeComponents(reg);
        registerMaskComponents(reg);
        registerDevelopComponents(reg);
        registerNoiseAdjustment(reg);
        registerGeometryComponents(reg);
        registerBlendComponents(reg);
        registerRepairComponents(reg);
        registerChannelComponents(reg);
        registerOutputComponents(reg);
    });
    return reg;
}

void Registry::add(ComponentInfo info, ComponentFactory factory) {
    auto e = std::make_unique<Entry>();
    e->info = std::move(info);
    e->factory = std::move(factory);
    entries_.push_back(std::move(e));
}

const Registry::Entry* Registry::find(const std::string& id) const {
    for (const auto& e : entries_)
        if (e->info.id == id) return e.get();
    return nullptr;
}

std::unique_ptr<Component> Registry::create(const std::string& id) const {
    const Entry* e = find(id);
    if (!e) return nullptr;
    return e->factory(e->info);
}

}  // namespace astro
