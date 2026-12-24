#include "pipeline/Pipeline.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <future>
#include <new>
#include <filesystem>
#include <sstream>

#include "core/FileUtil.hpp"
#include "core/SystemInfo.hpp"
#include "algo/ToneCurve.hpp"
#include "pipeline/Json.hpp"
#include "core/FrameMeasures.hpp"
#include "i18n/I18n.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace astro {

int Pipeline::addStep(const std::string& componentId, int insertAt) {
    statusCount_ = 0;  // step indices change: forget the last run's status
    stepInputs_.clear();
    stepIsFrame_.clear();
    stepMasks_.clear();
    stepFull_.clear();
    auto c = Registry::instance().create(componentId);
    if (!c) return -1;
    PipelineStep s;
    s.component = std::move(c);
    if (insertAt < 0 || insertAt >= static_cast<int>(steps.size())) {
        steps.push_back(std::move(s));
        return static_cast<int>(steps.size()) - 1;
    }
    steps.insert(steps.begin() + insertAt, std::move(s));
    return insertAt;
}

bool Pipeline::removeStep(int index) {
    statusCount_ = 0;
    stepInputs_.clear();
    stepIsFrame_.clear();
    stepMasks_.clear();
    stepFull_.clear();
    if (index < 0 || index >= static_cast<int>(steps.size())) return false;
    steps.erase(steps.begin() + index);
    return true;
}

bool Pipeline::moveStep(int from, int to) {
    statusCount_ = 0;
    stepInputs_.clear();
    stepIsFrame_.clear();
    stepMasks_.clear();
    stepFull_.clear();
    const int n = static_cast<int>(steps.size());
    if (from < 0 || from >= n || to < 0 || to >= n) return false;
    if (from == to) return true;
    PipelineStep s = std::move(steps[from]);
    steps.erase(steps.begin() + from);
    steps.insert(steps.begin() + to, std::move(s));
    return true;
}

Component* Pipeline::step(int index) {
    if (index < 0 || index >= static_cast<int>(steps.size())) return nullptr;
    return steps[index].component.get();
}

StepStatus Pipeline::stepStatus(int index) const {
    if (!status_ || index < 0 || index >= statusCount_) return StepStatus::None;
    return static_cast<StepStatus>(status_[index].load());
}

void Pipeline::setStatus(int index, StepStatus s) {
    if (status_ && index >= 0 && index < statusCount_) status_[index].store(static_cast<int>(s));
}

std::vector<std::string> Pipeline::plannedOutputs() const {
    std::vector<std::string> lights, out;
    for (const auto& st : steps)
        if (st.enabled && st.component && st.component->info().id == "input.files")
            for (const auto& l : st.component->params.getList("lights")) lights.push_back(l);
    for (const auto& st : steps)
        if (st.enabled && st.component) st.component->plannedOutputs(lights, out);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<std::string> Pipeline::existingOutputs() const {
    std::vector<std::string> found;
    if (outputDir.empty()) return found;
    for (const auto& name : plannedOutputs()) {
        const bool folder = !name.empty() && name.back() == '/';
        const std::string n = folder ? name.substr(0, name.size() - 1) : name;
        std::error_code ec;
        const auto p = u8path(outputDir) / u8path(n);
        if (folder ? std::filesystem::is_directory(p, ec) : std::filesystem::exists(p, ec)) found.push_back(name);
    }
    return found;
}

int Pipeline::nextRunNumber() const {
    int maxNo = 0;
    if (outputDir.empty()) return 1;
    std::vector<std::pair<std::string, std::string>> bases;  // stem, extension ("" for folders)
    for (const auto& name : plannedOutputs()) {
        if (!name.empty() && name.back() == '/') bases.emplace_back(name.substr(0, name.size() - 1), "");
        else bases.emplace_back(pathToUtf8(u8path(name).stem()), pathToUtf8(u8path(name).extension()));
    }
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(u8path(outputDir), ec)) {
        const std::string fn = pathToUtf8(e.path().filename());
        for (const auto& b : bases) {
            // <stem>_NNNN<ext>
            const size_t need = b.first.size() + 5 + b.second.size();
            if (fn.size() != need || fn.compare(0, b.first.size(), b.first) != 0 || fn[b.first.size()] != '_') continue;
            if (fn.compare(fn.size() - b.second.size(), b.second.size(), b.second) != 0) continue;
            const std::string digits = fn.substr(b.first.size() + 1, 4);
            if (digits.find_first_not_of("0123456789") != std::string::npos) continue;
            maxNo = std::max(maxNo, std::stoi(digits));
        }
    }
    return maxNo + 1;
}

ImagePtr Pipeline::stepInput(int index) const {
    if (index < 0 || index >= static_cast<int>(stepInputs_.size())) return nullptr;
    return stepInputs_[index];
}

ImagePtr Pipeline::stepInputMask(int index) const {
    if (index < 0 || index >= static_cast<int>(stepMasks_.size())) return nullptr;
    return stepMasks_[index];
}

const StepFullInput* Pipeline::stepFullInput(int index) const {
    if (index < 0 || index >= static_cast<int>(stepFull_.size()) || !stepFull_[index].image) return nullptr;
    return &stepFull_[index];
}

void Pipeline::keepInput(int index) {
    ProcessContext& ctx = context;
    if (!ctx.imageStage || !ctx.result) return;
    keepImageInput(index, *ctx.result, ctx.mask, false);
}

void Pipeline::keepImageInput(int index, const Image& img, const ImagePtr& mask, bool frame) {
    if (index < 0 || index >= static_cast<int>(stepInputs_.size())) return;
    stepInputs_[index] = std::make_shared<Image>(downscaleForPreview(img, previewMaxDim));
    stepIsFrame_[index] = frame;
    stepMasks_[index] = nullptr;
    if (mask) {  // same size as the downscaled input (Bayer previews keep whole 2x2 cells)
        const Image m = downscaleForPreview(*mask, previewMaxDim);
        const Image& in = *stepInputs_[index];
        stepMasks_[index] = std::make_shared<Image>(cropImage(m, 0, 0, in.width, in.height));
    }
    if (index < static_cast<int>(steps.size()) && steps[index].keepFullInput) {
        stepFull_[index].image = std::make_shared<Image>(img);  // the image is modified in place later
        stepFull_[index].mask = mask;                           // masks are replaced, never modified
        // the preview and the detail crops of the editor measure the whole frame on the kept image
        stepFull_[index].measures = std::make_shared<FrameMeasures>(std::weak_ptr<const Image>(stepFull_[index].image));
        stepInputs_[index]->meta.frame = stepFull_[index].measures;
    }
}

// First enabled light frame: the frame shown in the editors of the per-frame steps
FrameRef* Pipeline::previewFrame() {
    for (FrameRef& f : context.list(FrameRole::Light))
        if (f.enabled) return &f;
    return nullptr;
}

bool Pipeline::stepInputIsFrame(int index) const {
    return index >= 0 && index < static_cast<int>(stepIsFrame_.size()) && stepIsFrame_[index];
}

// Applies an image transform to the single image, honouring the selection mask
void Pipeline::applyTransform(Component* t, ProcessContext& ctx) {
    Image& img = *ctx.result;
    checkBayerInput(*t, img);
    if (t->isMaskOperation() || !ctx.mask) {
        t->apply(img, ctx);
        return;
    }
    const Image before = img;
    t->apply(img, ctx);
    const Image& m = *ctx.mask;
    if (img.width != m.width || img.height != m.height || img.width != before.width || img.height != before.height) {
        ctx.warn(tr("画像のサイズが変わったため、選択マスクを解除しました（") + t->info().name + tr("）"));
        ctx.mask.reset();
        return;
    }
    if (img.channels != before.channels) {
        ctx.warn(tr("「") + t->info().name + tr("」は色数が変わるため、選択マスクを使わずに画像全体に適用しました"));
        return;
    }
    const float* mk = m.plane(0);
    for (int c = 0; c < img.channels; ++c) {
        float* p = img.plane(c);
        const float* b = before.plane(c);
        for (size_t i = 0; i < img.planeSize(); ++i) p[i] = b[i] + mk[i] * (p[i] - b[i]);
    }
}

std::string Pipeline::signatureBefore(int index) const {
    std::string sig = deferCalibration ? "defer;" : "nodefer;";
    for (int i = 0; i < index && i < static_cast<int>(steps.size()); ++i) {
        const PipelineStep& st = steps[i];
        if (!st.component) continue;
        sig += st.component->info().id;
        sig += st.enabled ? "+" : "-";
        for (const auto& spec : st.component->info().params) {
            sig += spec.key;
            sig += '=';
            sig += st.component->params.get(spec.key);
            sig += '\x1f';
        }
        sig += '\x1e';
    }
    return sig;
}

bool Pipeline::canReuseStackedImage(int stopBefore) const {
    return reuseStackedImage && stopBefore >= 0 && stageCache_.image && stageCache_.start >= 0 &&
           stopBefore >= stageCache_.start && stageCache_.start <= static_cast<int>(steps.size()) &&
           signatureBefore(stageCache_.start) == stageCache_.signature;
}

void Pipeline::run(Progress& progress, int stopBefore) {
    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now();

    ProcessContext& ctx = context;
    const bool reuse = canReuseStackedImage(stopBefore);
    if (reuse) {
        // keep frames, masters and registration of the last run; restart from the stacked image
        ctx.warnings.clear();
        ctx.result = std::make_shared<Image>(*stageCache_.image);
        ctx.mask.reset();
        ctx.imageStage = true;
    } else {
        ctx.reset();
        stageCache_ = StageCache();
    }
    ctx.progress = &progress;
    ctx.outputDir = outputDir;
    {
        const std::string mode = nextRunNaming.empty() ? outputMode : nextRunNaming;
        nextRunNaming.clear();
        ctx.numberOutputs = mode != "overwrite";
        ctx.runNumber = ctx.numberOutputs ? nextRunNumber() : 0;
    }
    // 0 = automatic (share of physical RAM, but no more than is free now: other apps, the last results)
    ctx.memoryBudget = memoryBudgetMB > 0 ? static_cast<size_t>(memoryBudgetMB) << 20 : autoMemoryBudget();
#if defined(__APPLE__) && TARGET_OS_IPHONE
    // iPhone / iPad: the system stops the app beyond its share of the memory, so a set value too (a sequence
    // made on a computer) is no more than what is free
    constexpr bool capSetValue = true;
#else
    constexpr bool capSetValue = false;
#endif
    if (memoryBudgetMB <= 0 || capSetValue) {
        const uint64_t gb = uint64_t(1) << 30;
        const uint64_t avail = availableMemoryBytes();
        // room for the decode buffers, the result and the app itself
        const uint64_t usable = avail > 3 * gb ? avail - 2 * gb : avail / 3;
        if (avail > 0 && usable < ctx.memoryBudget) {
            ctx.memoryBudget = static_cast<size_t>(std::max<uint64_t>(usable, uint64_t(512) << 20));
            std::ostringstream os;
            os.precision(1);
            os << std::fixed << tr("メモリの空きが少ないため、フレームに使うメモリを ") << double(ctx.memoryBudget) / gb
               << tr(" GB にします（空き ") << double(avail) / gb << tr(" GB。入りきらない分は一時ファイルを使います）");
            progress.info(os.str());
        }
    }
    {
        std::filesystem::path base = outputDir.empty() ? std::filesystem::temp_directory_path() : u8path(outputDir);
        ctx.workDir = pathToUtf8(base / "_astrostudio_work");
        std::error_code ec;
        if (!reuse) std::filesystem::remove_all(u8path(ctx.workDir) / "frames", ec);  // frames of the last run
    }
    hasRun_ = true;
    if (stopBefore >= 0) ctx.numberOutputs = false;  // nothing is saved
    if (ctx.numberOutputs && !outputDir.empty() && !plannedOutputs().empty()) {
        char num[16];
        std::snprintf(num, sizeof(num), "%04d", ctx.runNumber);
        progress.info(std::string(tr("出力ファイルには連番 _")) + num + tr(" を付けます（上書きしません）"));
    }

    statusCount_ = static_cast<int>(steps.size());
    status_.reset(new std::atomic<int>[static_cast<size_t>(std::max(1, statusCount_))]);
    stepInputs_.assign(steps.size(), nullptr);
    stepIsFrame_.assign(steps.size(), false);
    stepMasks_.assign(steps.size(), nullptr);
    stepFull_.assign(steps.size(), StepFullInput());
    std::vector<int> active;
    int skippedOutputs = 0;
    for (int i = 0; i < static_cast<int>(steps.size()); ++i) {
        bool on = steps[i].enabled && steps[i].component && (stopBefore < 0 || i < stopBefore);
        const bool notReached = stopBefore >= 0 && i >= stopBefore;
        if (on && stopBefore >= 0 && steps[i].component->info().id.rfind("output.", 0) == 0) {
            on = false;  // "run up to here" prepares the editor preview only
            ++skippedOutputs;
        }
        if (reuse && i < stageCache_.start) {
            status_[i].store(static_cast<int>(on ? StepStatus::Done : StepStatus::Skipped));
            continue;  // done in the last run
        }
        status_[i].store(static_cast<int>(on || notReached ? StepStatus::None : StepStatus::Skipped));
        if (on) active.push_back(i);
    }
    if (active.empty() && stopBefore < 0) throw ProcessError(tr("実行する処理がありません"));
    if (reuse) {
        const Component* last = stageCache_.start > 0 ? steps[stageCache_.start - 1].component.get() : nullptr;
        progress.info(tr("前回の実行でスタックした画像を再利用します") +
                      (last ? tr("（「") + last->info().name + tr("」までは再実行しません）") : std::string()));
    }
    if (skippedOutputs > 0) progress.info(tr("途中までの実行では、ファイルの保存は行いません"));

    resetMemoryGuardNote();
    try {
        runSteps(active, progress);
    } catch (const CancelledError&) {
        for (int i = 0; i < statusCount_; ++i)
            if (stepStatus(i) == StepStatus::Running) setStatus(i, StepStatus::None);
        throw;
    } catch (const std::bad_alloc&) {
        // out of memory: which step, how much was used and what to do (instead of "bad allocation")
        std::string name;
        for (int i = 0; i < statusCount_; ++i)
            if (stepStatus(i) == StepStatus::Running) {
                if (name.empty() && steps[i].component) name = steps[i].component->info().name;
                setStatus(i, StepStatus::Failed);
            }
        const double gb = double(uint64_t(1) << 30);
        std::ostringstream os;
        os.precision(1);
        os << std::fixed << tr("メモリが足りません") << (name.empty() ? std::string() : tr("（「") + name + tr("」）"))
           << tr("。フレームに使うメモリ ") << double(ctx.memoryBudget) / gb << " GB";
        if (const uint64_t avail = availableMemoryBytes()) os << tr("・今の空き ") << double(avail) / gb << " GB";
        // iPhone / iPad: why the temporary files could not stand in for memory
        if (const std::string note = memoryGuardNote(); !note.empty()) os << tr("。") << note;
        os << tr("。設定の「メモリ」を「手動」にして小さくすると、入りきらないフレームは出力フォルダの _astrostudio_work の一時ファイルで処理します（結果は同じです）。ほかのアプリを閉じても空きが増えます");
        throw ProcessError(os.str());
    } catch (...) {
        for (int i = 0; i < statusCount_; ++i)
            if (stepStatus(i) == StepStatus::Running) setStatus(i, StepStatus::Failed);
        throw;
    }

    if (stopBefore < 0 && !context.imageStage) {
        int lights = 0;
        for (const FrameRef& f : context.list(FrameRole::Light)) lights += f.enabled ? 1 : 0;
        if (lights == 1)
            progress.info(tr("ライトが1枚でスタックしないため、処理は「処理後ライト」に適用しました"
                          "（仕上げだけなら「単一画像読み込み」を使うと、途中までの実行でスタック結果の再利用などが使えます）"));
    }
    if (stopBefore >= 0) {  // input of the step being edited
        if (context.imageStage) {
            keepInput(stopBefore);
        } else if (FrameRef* f = previewFrame()) {
            // per-frame step: the first light frame with everything before the step applied
            ImagePtr img = context.loadFrame(*f);
            keepImageInput(stopBefore, *img, nullptr, true);
        }
    }

    const double sec = std::chrono::duration<double>(clock::now() - t0).count();
    std::ostringstream os;
    os.precision(1);
    os << std::fixed << (stopBefore >= 0 ? tr("途中まで完了 (") : tr("完了 (")) << sec << tr(" 秒)");
    if (!ctx.warnings.empty()) os << tr("  警告 ") << ctx.warnings.size() << tr(" 件");
    progress.info(os.str());
}

void Pipeline::runSteps(const std::vector<int>& active, Progress& progress) {
    ProcessContext& ctx = context;
    const double n = static_cast<double>(active.size());
    for (size_t a = 0; a < active.size(); ++a) {
        progress.throwIfCancelled();
        Component* comp = steps[active[a]].component.get();
        const ComponentInfo& info = comp->info();
        if (ctx.imageStage && ctx.result && !stageCache_.image && reuseStackedImage) {
            stageCache_.image = std::make_shared<Image>(*ctx.result);
            stageCache_.start = active[a];
            stageCache_.signature = signatureBefore(active[a]);
        }

        if (info.kind == ComponentKind::Context) {
            progress.setRange(a / n, 1.0 / n);
            setStatus(active[a], StepStatus::Running);
            progress.info("▶ " + info.name);
            progress.report(0.0, info.name);
            keepInput(active[a]);
            comp->run(ctx);
            setStatus(active[a], StepStatus::Done);
            progress.report(1.0, info.name);
            continue;
        }

        // Fuse consecutive transforms
        size_t b = a;
        while (b + 1 < active.size() &&
               steps[active[b + 1]].component->info().kind == ComponentKind::Transform)
            ++b;
        std::vector<Component*> chain;
        std::vector<int> chainIdx;
        std::string names;
        for (size_t k = a; k <= b; ++k) {
            Component* t = steps[active[k]].component.get();
            t->active = true;
            setStatus(active[k], StepStatus::Running);
            t->prepare(ctx);
            if (!t->active) setStatus(active[k], StepStatus::Skipped);
            if (t->active) {
                chain.push_back(t);
                chainIdx.push_back(active[k]);
                if (!names.empty()) names += " → ";
                names += t->info().name;
            }
        }
        progress.setRange(a / n, (b - a + 1) / n);
        if (!ctx.imageStage) {
            for (size_t k = 0; k < chain.size();) {
                if (chain[k]->isMaskOperation()) {
                    ctx.warn(tr("「") + chain[k]->info().name + tr("」はスタック後（1枚の画像）にだけ使えます。スキップしました"));
                    setStatus(chainIdx[k], StepStatus::Skipped);
                    chain.erase(chain.begin() + k);
                    chainIdx.erase(chainIdx.begin() + k);
                } else {
                    ++k;
                }
            }
        }
        const bool canDefer = deferCalibration && !ctx.imageStage && !chain.empty() &&
                              std::all_of(chain.begin(), chain.end(), [](Component* t) { return t->deferrable(); });
        if (canDefer) {
            // editor previews: the first light frame before each of these steps
            if (FrameRef* f = previewFrame()) {
                ImagePtr img = std::make_shared<Image>(*ctx.loadFrame(*f));
                for (size_t k = 0; k < chain.size(); ++k) {
                    keepImageInput(chainIdx[k], *img, nullptr, true);
                    if (k + 1 < chain.size()) chain[k]->apply(*img, ctx);
                }
            }
            // nothing is read or written now: applied when each frame is loaded
            // (registration, stacking, saving, preview)
            ctx.deferred.insert(ctx.deferred.end(), chain.begin(), chain.end());
            progress.info("▶ " + names + tr("（各フレームを読み込むときに適用します）"));
        } else if (!chain.empty()) {
            progress.info("▶ " + names);
            if (ctx.imageStage) {
                if (!ctx.result) throw ProcessError(tr("処理対象の画像がありません"));
                for (size_t k = 0; k < chain.size(); ++k) {
                    keepInput(chainIdx[k]);
                    applyTransform(chain[k], ctx);
                }
            } else {
                auto& lights = ctx.list(FrameRole::Light);
                if (lights.empty()) ctx.warn(tr("ライトフレームがないため「") + names + tr("」をスキップしました"));
                std::vector<size_t> order;
                for (size_t i = 0; i < lights.size(); ++i)
                    if (lights[i].enabled) order.push_back(i);
                const size_t total = order.size();
                // Decode the next frames in the background while the current one is processed
                const size_t depth = static_cast<size_t>(ctx.decodeThreads());
                std::deque<std::future<ImagePtr>> ahead;
                size_t launched = 0;
                // iPhone / iPad (the system stops the app beyond its share of the memory): a frame more is read
                // ahead only while the share has room for it beside the work on the current one (the frame
                // read, its development, a frame being written) — 36 MP RAWs on a 4 GB iPhone: one ahead
                auto roomForAnother = [&]() -> bool {
#if defined(__APPLE__) && TARGET_OS_IPHONE
                    if (ahead.empty() || total == 0) return true;
                    const ImageHeader& h = lights[order[0]].header;
                    const uint64_t px = uint64_t(std::max(0, h.width)) * uint64_t(std::max(0, h.height));
                    const uint64_t in = px * uint64_t(std::max(1, h.channels)) * sizeof(float);
                    const uint64_t out = px * uint64_t(std::max(3, h.channels)) * sizeof(float);
                    const uint64_t avail = availableMemoryBytes();
                    if (px == 0 || avail == 0) return true;
                    const uint64_t need = uint64_t(ahead.size()) * (in * 5 / 2) + in + out * 2 + (uint64_t(384) << 20);
                    return avail > need;
#else
                    return true;
#endif
                };
#if defined(__APPLE__) && TARGET_OS_IPHONE
                // iPhone / iPad: frames too large to stay in memory go to the work folder — say so now when the
                // storage cannot hold them (instead of failing after many frames)
                if (total > 0) {
                    const ImageHeader& h = lights[order[0]].header;
                    const uint64_t px = uint64_t(std::max(0, h.width)) * uint64_t(std::max(0, h.height));
                    const uint64_t out = px * uint64_t(std::max(3, h.channels)) * sizeof(float);
                    const uint64_t avail = availableMemoryBytes();
                    std::error_code ec;
                    const auto space = std::filesystem::space(u8path(ctx.workDir).parent_path(), ec);
                    const uint64_t need = uint64_t(total) * out, gb = uint64_t(1) << 30;
                    if (px > 0 && avail > 0 && avail <= out * 3 + (uint64_t(512) << 20) && !ec &&
                        uint64_t(space.available) < need + gb) {
                        std::ostringstream os;
                        os.precision(1);
                        os << std::fixed << tr("作業用の一時ファイルに使うストレージが足りません（フレーム ") << total
                           << tr(" 枚で約 ") << double(need) / gb << tr(" GB・空き ") << double(space.available) / gb
                           << tr(" GB）。ストレージを空けるか、ライトフレームを減らしてください");
                        throw ProcessError(os.str());
                    }
                }
#endif
                auto launch = [&]() {
                    while (launched < total && ahead.size() < depth && roomForAnother()) {
                        FrameRef* fr = &lights[order[launched++]];
                        ahead.push_back(std::async(std::launch::async, [&ctx, fr]() { return ctx.loadFrame(*fr); }));
                    }
                };
                try {
                    for (size_t done = 0; done < total; ++done) {
                        launch();
                        FrameRef& f = lights[order[done]];
                        progress.throwIfCancelled();
                        progress.report(double(done) / std::max<size_t>(1, total),
                                        names + ": " + f.displayName() + " (" + std::to_string(done + 1) + "/" +
                                            std::to_string(total) + ")");
                        ImagePtr img = ahead.front().get();
                        ahead.pop_front();
                        if (&f == previewFrame()) {
                            // editor previews of the per-frame steps: the first light frame
                            for (size_t k = 0; k < chain.size(); ++k) {
                                keepImageInput(chainIdx[k], *img, nullptr, true);
                                checkBayerInput(*chain[k], *img);
                                chain[k]->apply(*img, ctx);
                            }
                        } else {
                            for (Component* t : chain) {
                                checkBayerInput(*t, *img);
                                t->apply(*img, ctx);
                            }
                        }
                        ctx.storeFrame(f, img, order[done], /*async*/ true);
                    }
                    ctx.flushWrites();
                } catch (...) {
                    for (auto& fu : ahead) if (fu.valid()) fu.wait();
                    try { ctx.flushWrites(); } catch (...) {}
                    throw;
                }
            }
            for (Component* t : chain) t->finish(ctx);
        }
        for (size_t k = a; k <= b; ++k)
            if (stepStatus(active[k]) == StepStatus::Running) setStatus(active[k], StepStatus::Done);
        progress.report(1.0);
        a = b;
    }
}

// ---------------------------------------------------------------- JSON

std::string Pipeline::toJson() const {
    Json root = Json::object();
    root.set("format", Json::string("AstroStudioPipeline"));
    root.set("version", Json::number(1));
    root.set("outputDir", Json::string(outputDir));
    root.set("memoryBudgetMB", Json::number(memoryBudgetMB));
    root.set("deferCalibration", Json::boolean(deferCalibration));
    root.set("outputMode", Json::string(outputMode));
    Json arr = Json::array();
    for (const auto& s : steps) {
        if (!s.component) continue;
        Json js = Json::object();
        js.set("component", Json::string(s.component->info().id));
        js.set("enabled", Json::boolean(s.enabled));
        Json params = Json::object();
        for (const auto& spec : s.component->info().params) {
            const std::string v = s.component->params.get(spec.key);
            if (spec.type == ParamType::FileList) {
                Json list = Json::array();
                for (const auto& p : splitLines(v)) list.push(Json::string(p));
                params.set(spec.key, list);
            } else {
                params.set(spec.key, Json::string(v));
            }
        }
        js.set("params", params);
        arr.push(js);
    }
    root.set("steps", arr);
    return root.dump(2);
}

bool Pipeline::fromJson(const std::string& text, std::string& error) {
    Json root;
    if (!Json::parse(text, root, error)) return false;
    const Json* fmt = root.get("format");
    if (!root.isObject() || !fmt || fmt->asString() != "AstroStudioPipeline") {
        error = tr("AstroStudio の処理フローファイルではありません");
        return false;
    }
    std::vector<PipelineStep> newSteps;
    const Json* arr = root.get("steps");
    if (arr && arr->isArray()) {
        for (const Json& js : arr->items()) {
            const Json* id = js.get("component");
            if (!id) continue;
            auto c = Registry::instance().create(id->asString());
            if (!c) {
                error = tr("不明なコンポーネント: ") + id->asString();
                return false;
            }
            PipelineStep s;
            s.component = std::move(c);
            if (const Json* en = js.get("enabled")) s.enabled = en->asBool(true);
            if (const Json* params = js.get("params")) {
                for (const auto& m : params->members()) {
                    if (m.second.isArray()) {
                        std::vector<std::string> list;
                        for (const auto& it : m.second.items()) list.push_back(it.toText());
                        s.component->params.set(m.first, joinLines(list));
                    } else {
                        s.component->params.set(m.first, m.second.toText());
                    }
                }
            }
            newSteps.push_back(std::move(s));
        }
    }
    steps = std::move(newSteps);
    statusCount_ = 0;
    stepInputs_.clear();
    stepIsFrame_.clear();
    stepMasks_.clear();
    stepFull_.clear();
    if (const Json* o = root.get("outputDir")) outputDir = o->asString();
    if (const Json* m = root.get("memoryBudgetMB")) memoryBudgetMB = static_cast<int>(m->asNumber(0));
    if (const Json* d = root.get("deferCalibration")) deferCalibration = d->asBool(true);
    if (const Json* o = root.get("outputMode")) outputMode = o->asString().empty() ? "number" : o->asString();
    hasRun_ = false;
    context.reset();
    return true;
}

bool Pipeline::loadPreset(const std::string& name) {
    using Overrides = std::vector<std::pair<std::string, std::string>>;
    std::vector<std::pair<std::string, Overrides>> list;
    auto add = [&](const char* id, Overrides o = {}) { list.emplace_back(id, std::move(o)); };
    const std::vector<const char*> calib = {"input.files", "master.bias", "master.darkflat", "master.dark",
                                            "master.flat", "calib.dark", "calib.flat", "calib.cosmetic"};
    if (name == "calibration") {
        loadDefaultCalibration();
        return true;
    } else if (name == "calibration_color") {
        for (auto id : calib) add(id);
        for (auto id : {"color.white_balance", "color.debayer", "color.camera_matrix", "output.save_masters",
                        "output.save_frames", "output.save_tiff"})
            add(id);
    } else if (name == "stack_color") {
        for (auto id : calib) add(id);
        for (auto id : {"register.stars", "stack.integrate", "color.white_balance", "color.debayer",
                        "color.camera_matrix", "output.save_masters"})
            add(id);
        add("output.save_image", {{"fileName", "stack_linear.fits"}});
        add("tone.autostretch");
        add("tone.curves");
        add("output.save_tiff", {{"stretch", "none"}, {"fileName", "result.tif"}});
    } else if (name == "develop_image") {
        for (auto id : {"input.image", "color.white_balance", "color.debayer", "color.camera_matrix",
                        "output.save_image", "output.save_tiff"})
            add(id);
    } else if (name == "finish_image") {
        add("input.image");
        add("tone.autostretch");
        add("tone.curves");
        add("tone.levels");
        add("output.save_tiff", {{"stretch", "none"}});
    } else {
        return false;
    }
    steps.clear();
    statusCount_ = 0;
    stepInputs_.clear();
    stepIsFrame_.clear();
    stepMasks_.clear();
    stepFull_.clear();
    for (const auto& item : list) {
        const int i = addStep(item.first);
        if (i < 0) continue;
        for (const auto& kv : item.second) steps[i].component->params.set(kv.first, kv.second);
    }
    return true;
}

void Pipeline::loadDefaultCalibration() {
    steps.clear();
    for (const char* id : {"input.files", "master.bias", "master.darkflat", "master.dark", "master.flat",
                           "calib.dark", "calib.flat", "calib.cosmetic", "output.save_masters",
                           "output.save_frames"})
        addStep(id);
}

}  // namespace astro
