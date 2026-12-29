#include "PolarAlignModel.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMutexLocker>
#include <QSettings>
#include <QThread>
#include <QtConcurrent>
#include <cmath>

#include "I18n.h"
#include "Sites.h"

namespace {

constexpr double kPi = 3.14159265358979323846;

QJsonObject takeJson(char* p) {
    if (!p) return {};
    const QJsonObject o = QJsonDocument::fromJson(QByteArray(p)).object();
    as_string_free(p);
    return o;
}

QByteArray compact(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }

double nowSeconds() { return double(QDateTime::currentMSecsSinceEpoch()) / 1000.0; }

}  // namespace

// ---------------------------------------------------------------- the picture for QML

QImage PolarImages::requestImage(const QString&, QSize* size, const QSize&) {
    QMutexLocker g(&lock_);
    if (size) *size = image_.size();
    return image_;
}

void PolarImages::set(const QImage& img) {
    QMutexLocker g(&lock_);
    image_ = img;
}

// ---------------------------------------------------------------- the model

PolarAlignModel::PolarAlignModel(QObject* parent) : QObject(parent), images_(new PolarImages) {
    cameraPool_.setMaxThreadCount(1);
    cameraPool_.setExpiryTimeout(-1);
    analysisPool_.setMaxThreadCount(1);
    renderPool_.setMaxThreadCount(1);
    QSettings st;
    cameraId_ = st.value(QStringLiteral("polar/camera")).toString();
    exposure_ = st.value(QStringLiteral("polar/exposure"), 1.0).toDouble();
    seconds_->store(exposure_);
    method_ = st.value(QStringLiteral("polar/method"), QStringLiteral("rotate")).toString();
    if (method_ != QLatin1String("reticle") && method_ != QLatin1String("drift")) method_ = QStringLiteral("rotate");
    fov_ = st.value(QStringLiteral("polar/fov"), 0.0).toDouble();
    refraction_ = st.value(QStringLiteral("polar/refraction"), true).toBool();
    reticleInverted_ = st.value(QStringLiteral("polar/inverted"), true).toBool();
    mirrored_ = st.value(QStringLiteral("polar/mirrored"), false).toBool();
    manualScale_ = st.value(QStringLiteral("polar/scale"), 0.0).toDouble();

    controlTimer_.setInterval(5000);
    connect(&controlTimer_, &QTimer::timeout, this, &PolarAlignModel::refreshControls);
    clock_.setInterval(1000);
    connect(&clock_, &QTimer::timeout, this, &PolarAlignModel::tick);
    clock_.start();
    connect(&Sites::instance(), &Sites::changed, this, [this] {
        tick();
        recomputeError();
        emit driftChanged();
    });
    tick();
}

PolarAlignModel::~PolarAlignModel() {
    cancel_->store(true);
    cameraPool_.waitForDone(5000);
    analysisPool_.waitForDone();
    renderPool_.waitForDone();
}

void PolarAlignModel::setStatus(const QString& s) {
    if (s == status_) return;
    status_ = s;
    emit statusChanged();
}

// ---------------------------------------------------------------- the camera

QVariantList PolarAlignModel::cameras() const {
    QVariantList out;
    for (const CameraItem& c : listing_.cameras) out << c.toMap();
    return out;
}

void PolarAlignModel::setCameraId(const QString& id) {
    if (id == cameraId_ || camera_) return;
    cameraId_ = id;
    QSettings().setValue(QStringLiteral("polar/camera"), id);
    emit camerasChanged();
}

QVariantMap PolarAlignModel::selectedCamera() const {
    for (const CameraItem& c : listing_.cameras)
        if (c.id == cameraId_) return c.toMap();
    return {};
}

bool PolarAlignModel::isSimulator() const { return camera_ && camera_->item().id.startsWith(QLatin1String("sim:")); }

QVariantList PolarAlignModel::cameraControls() const {
    QVariantList out;
    for (const CameraControl& c : controls_)
        if (c.id != QLatin1String("exposure") && !c.id.startsWith(QLatin1String("sim_"))) out << c.toMap();
    return out;
}

QVariantList PolarAlignModel::simulatorControls() const {
    QVariantList out;
    for (const CameraControl& c : controls_)
        if (c.id.startsWith(QLatin1String("sim_"))) out << c.toMap();
    return out;
}

double PolarAlignModel::controlValue(const QString& id, double fallback) const {
    for (const CameraControl& c : controls_)
        if (c.id == id) return c.value;
    return fallback;
}

void PolarAlignModel::setExposure(double s) {
    s = std::max(0.0001, std::min(60.0, s));
    if (s == exposure_) return;
    exposure_ = s;
    seconds_->store(s);
    QSettings().setValue(QStringLiteral("polar/exposure"), s);
    emit cameraChanged();
}

// the drivers' settings (those of the live stack: INDI, the ZWO and Player One SDKs) and the site
void PolarAlignModel::configureDrivers() {
    QSettings st;
    const ObservingSite site = Sites::instance().current();
    QStringList libs;
    const QString lib = st.value(QStringLiteral("zwo/library")).toString();
    if (!lib.isEmpty()) libs << lib;
    const QString po = st.value(QStringLiteral("playerone/library")).toString();
    CameraDevice::configure(st.value(QStringLiteral("indi/enabled"), false).toBool(),
                            st.value(QStringLiteral("indi/host"), QStringLiteral("localhost")).toString(),
                            st.value(QStringLiteral("indi/port"), 7624).toInt(), libs, po.isEmpty() ? QStringList() : QStringList{po}, site.latitude, site.longitude);
}

void PolarAlignModel::refreshCameras() {
    if (listingBusy_) return;
    listingBusy_ = true;
    emit camerasChanged();
    configureDrivers();
    (void)QtConcurrent::run([this] {
        const CameraListing l = CameraDevice::list();
        onMain([this, l] {
            listingBusy_ = false;
            listing_ = l;
            bool found = false;
            for (const CameraItem& c : l.cameras) found = found || c.id == cameraId_;
            if (!found && !camera_) {
                // a polar camera: the simulator's pole view first when nothing was chosen
                cameraId_.clear();
                for (const CameraItem& c : l.cameras)
                    if (c.id == QLatin1String("sim:polar")) cameraId_ = c.id;
                if (cameraId_.isEmpty() && !l.cameras.isEmpty()) cameraId_ = l.cameras.first().id;
            }
            emit camerasChanged();
        });
    });
}

void PolarAlignModel::connectAndStart() {
    CameraItem item;
    bool found = false;
    for (const CameraItem& c : listing_.cameras)
        if (c.id == cameraId_) {
            item = c;
            found = true;
        }
    if (!found || connecting_) return;
    disconnectCamera();
    connecting_ = true;
    linkStatus_ = L("%@ につないでいます…", item.name);
    emit statusChanged();
    emit cameraChanged();
    configureDrivers();
    cameraPool_.start([this, item] {
        QString error;
        auto d = CameraDevice::open(item, &error);
        const QVector<CameraControl> c = d ? d->controls() : QVector<CameraControl>();
        onMain([this, d, c, error] {
            connecting_ = false;
            if (!d) {
                linkStatus_ = L("つなげません: %@", error);
                emit statusChanged();
                emit cameraChanged();
                return;
            }
            camera_ = d;
            controls_ = c;
            for (const CameraControl& k : c)
                if (k.id == QLatin1String("exposure") && exposure_ < k.min) setExposure(k.min);
            linkStatus_ = L("%@ につなぎました", d->item().name);
            controlTimer_.start();
            emit statusChanged();
            emit cameraChanged();
            emit controlsChanged();
            start();
        });
    });
}

void PolarAlignModel::disconnectCamera() {
    stop();
    controlTimer_.stop();
    if (!camera_) return;
    const QString name = camera_->item().name;
    camera_.reset();  // (closed after a frame in progress)
    controls_.clear();
    linkStatus_ = L("%@ を切り離しました", name);
    emit statusChanged();
    emit cameraChanged();
    emit controlsChanged();
}

void PolarAlignModel::refreshControls() {
    auto c = camera_;
    if (!c) return;
    (void)QtConcurrent::run([this, c] {
        const QVector<CameraControl> v = c->controls();
        onMain([this, c, v] {
            if (camera_ != c) return;
            controls_ = v;
            emit controlsChanged();
        });
    });
}

void PolarAlignModel::setControl(const QString& id, double value) {
    auto c = camera_;
    if (!c) return;
    for (CameraControl& k : controls_)
        if (k.id == id) k.value = value;
    emit controlsChanged();
    (void)QtConcurrent::run([this, c, id, value] {
        QString error;
        const bool ok = c->set(id, value, &error);
        const QVector<CameraControl> v = c->controls();
        onMain([this, c, v, ok, error] {
            if (!ok) {
                linkStatus_ = L("設定できません: %@", error);
                emit statusChanged();
            }
            if (camera_ != c) return;
            controls_ = v;
            emit controlsChanged();
        });
    });
}

// frames one after another until stopped
void PolarAlignModel::start() {
    auto cam = camera_;
    if (!cam || looping_) return;
    cancel_->store(false);
    seconds_->store(exposure_);
    looping_ = true;
    linkStatus_ = L("撮影中");
    emit statusChanged();
    emit cameraChanged();
    auto cancel = cancel_;
    auto seconds = seconds_;
    cameraPool_.start([this, cam, cancel, seconds] {
        QString message;
        QElapsedTimer shown;
        shown.start();
        while (!cancel->load()) {
            const double s = seconds->load();
            const double started = nowSeconds();
            QString error;
            bool wasCancelled = false;
            const CoreImage img = cam->capture(
                s, false, [&] { return cancel->load(); },
                [&](double p) {
                    if (shown.elapsed() < 100) return;
                    shown.restart();
                    onMain([this, p] {
                        progress_ = p;
                        emit progressChanged();
                    });
                },
                &error, &wasCancelled);
            if (wasCancelled) break;
            if (!img) {
                message = L("撮影できません: ") + error;
                break;
            }
            const double mid = started + s / 2;
            onMain([this, img, mid] { handle(img, mid); });
        }
        onMain([this, message] {
            looping_ = false;
            progress_ = 0;
            linkStatus_ = message.isEmpty() ? L("止めました") : message;
            emit progressChanged();
            emit statusChanged();
            emit cameraChanged();
        });
    });
}

void PolarAlignModel::stop() { cancel_->store(true); }

void PolarAlignModel::setMethod(const QString& m) {
    if (m == method_ || (m != QLatin1String("rotate") && m != QLatin1String("reticle") && m != QLatin1String("drift"))) return;
    method_ = m;
    QSettings().setValue(QStringLiteral("polar/method"), m);
    emit methodChanged();
}

void PolarAlignModel::setZoom(double z) {
    if (z == zoom_) return;
    zoom_ = z;
    emit viewChanged();
}

void PolarAlignModel::setShowStars(bool v) {
    if (v == showStars_) return;
    showStars_ = v;
    emit viewChanged();
}

void PolarAlignModel::setFov(double v) {
    v = std::max(0.0, std::min(60.0, v));
    if (v == fov_) return;
    fov_ = v;
    QSettings().setValue(QStringLiteral("polar/fov"), v);
    emit settingsChanged();
}

void PolarAlignModel::setRefraction(bool v) {
    if (v == refraction_) return;
    refraction_ = v;
    QSettings().setValue(QStringLiteral("polar/refraction"), v);
    emit settingsChanged();
    recomputeError();
}

// ---------------------------------------------------------------- frames

void PolarAlignModel::tick() {
    const ObservingSite site = Sites::instance().current();
    QVariantMap p = takeJson(as_polar_pole_star(nowSeconds(), site.latitude, site.longitude)).toVariantMap();
    if (!p.isEmpty()) {
        const QVariantMap u = reticlePosition(p.value("hourAngle").toDouble());
        double a = std::atan2(u.value("x").toDouble(), -u.value("y").toDouble()) / kPi * 180;  // clockwise from the top
        if (a < 0) a += 360;
        const double h = a / 30;
        int hh = int(h), mm = int(std::lround((h - hh) * 60));
        if (mm == 60) {
            ++hh;
            mm = 0;
        }
        if (hh == 0) hh = 12;
        p["clock"] = L("%@ 時 %@ 分", hh, QStringLiteral("%1").arg(mm, 2, 10, QLatin1Char('0')));
        p["position"] = u;
    }
    poleStar_ = p;
    emit clockChanged();
}

QVariantMap PolarAlignModel::reticlePosition(double hourAngle) const {
    const double h = hourAngle * kPi / 180;
    // facing north the star turns counter-clockwise (west is left); facing south clockwise
    double x = south() ? std::sin(h) : -std::sin(h);
    double y = -std::cos(h);
    if (reticleInverted_) {
        x = -x;
        y = -y;
    }
    return {{"x", x}, {"y", y}};
}

void PolarAlignModel::setReticleInverted(bool v) {
    if (v == reticleInverted_) return;
    reticleInverted_ = v;
    QSettings().setValue(QStringLiteral("polar/inverted"), v);
    tick();
}

QString PolarAlignModel::timeText() const { return QLocale().toString(QTime::currentTime(), QStringLiteral("HH:mm:ss")); }

bool PolarAlignModel::south() const { return Sites::instance().current().latitude < 0; }

void PolarAlignModel::handle(const CoreImage& img, double time) {
    ++frames_;
    show(img);
    if (method_ == QLatin1String("drift")) detect(img, time);
    else solve(img, time);
}

void PolarAlignModel::show(const CoreImage& img) {
    if (rendering_) {
        nextRender_ = img;
        return;
    }
    rendering_ = true;
    renderPool_.start([this, img] {
        ASImageInfo info{};
        as_image_get_info(img.get(), &info);
        ASDisplayStretch s{};
        as_image_display_stretch(img.get(), AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, &s);
        const double k = std::min(1.0, 2400.0 / std::max(1, std::max(info.width, info.height)));
        const QImage q = ImageHandle::renderRegion(img, AS_PREVIEW_COLOR, s, 0, 0, info.width, info.height,
                                                   std::max(1, int(info.width * k)), std::max(1, int(info.height * k)));
        images_->set(q);
        const int w = info.width, h = info.height;
        onMain([this, w, h] {
            rendering_ = false;
            ++pictureSerial_;
            pictureW_ = w;
            pictureH_ = h;
            emit pictureChanged();
            if (nextRender_) {
                const CoreImage n = nextRender_;
                nextRender_.reset();
                show(n);
            }
        });
    });
}

// ---------------------------------------------------------------- plate solving and the rotation method

void PolarAlignModel::solve(const CoreImage& img, double time) {
    if (solving_) {
        pendingImage_ = img;  // the newest one waits
        pendingTime_ = time;
        return;
    }
    solving_ = true;
    emit solutionChanged();
    const ObservingSite s = Sites::instance().current();
    QJsonObject o{{"time", time}, {"latitude", s.latitude}, {"longitude", s.longitude}, {"refraction", refraction_ ? 1 : 0}};
    if (fov_ > 0) o["fov"] = fov_;
    else if (learnedFov_) o["fov"] = *learnedFov_;
    if (axis_) {
        o["axisX"] = axis_->x();
        o["axisY"] = axis_->y();
    }
    if (isSolved(solution_)) o["hint"] = solution_.value("wcs");
    const QByteArray json = compact(o);
    analysisPool_.start([this, img, json, time] {
        const QJsonObject r = takeJson(as_polar_solve(img.get(), json.constData()));
        onMain([this, r, time] {
            solving_ = false;
            solvedFrame(r.isEmpty() ? QJsonObject{{"ok", 0}, {"message", L("解析できません")}} : r, time);
            emit solutionChanged();
            if (pendingImage_) {
                const CoreImage p = pendingImage_;
                pendingImage_.reset();
                solve(p, pendingTime_);
            }
        });
    });
}

void PolarAlignModel::solvedFrame(const QJsonObject& r, double time) {
    if (!isSolved(r)) {
        ++failedInARow_;
        if (failedInARow_ >= 2) learnedFov_.reset();  // the field of view may have changed
        if (!(r.value("ok").toDouble() == 0 && isSolved(solution_) && failedInARow_ < 3)) solution_ = r;
        setStatus(r.value("message").toString());
        return;
    }
    failedInARow_ = 0;
    ++solvedCount_;
    if (fov_ == 0) learnedFov_ = r.value("fov").toDouble();
    solution_ = r;
    solutionTime_ = time;
    setStatus(L("星 %@ 個で位置がわかりました（画角 %@°・%@″/px%@）", r.value("matched").toInt(),
                QString::number(r.value("fov").toDouble(), 'f', 2), QString::number(r.value("scale").toDouble(), 'f', 1),
                r.value("mirrored").toDouble() != 0 ? L("・裏返し") : QString()));
    const QJsonObject wcs = r.value("wcs").toObject();
    if (step_ == 1) {
        const QJsonObject a = takeJson(as_polar_axis(compact(first_.value("wcs").toObject()).constData(), compact(wcs).constData()));
        if (a.value("ok").toDouble() != 0) {
            turned_ = a.value("angle").toDouble();
            turnedAxis_ = QPointF(a.value("x").toDouble(), a.value("y").toDouble());
        } else {
            turned_.reset();
            turnedAxis_.reset();
        }
        emit rotateChanged();
    } else if (step_ == 2) {
        const QJsonObject e = r.value("error").toObject();
        if (!e.isEmpty()) {
            error_ = e;
            history_ << e.value("total").toDouble();
            if (history_.size() > 400) history_ = history_.mid(history_.size() - 400);
            emit rotateChanged();
        }
    }
}

// the error again (refraction switched, the site changed), from the last solution
void PolarAlignModel::recomputeError() {
    if (step_ != 2 || !axis_ || !isSolved(solution_)) return;
    const ObservingSite s = Sites::instance().current();
    const QJsonObject o{{"time", solutionTime_}, {"latitude", s.latitude}, {"longitude", s.longitude}, {"refraction", refraction_ ? 1 : 0}};
    const QJsonObject e = takeJson(as_polar_error(compact(solution_.value("wcs").toObject()).constData(), axis_->x(), axis_->y(),
                                                  compact(o).constData()));
    if (e.value("ok").toDouble() != 0) {
        error_ = e;
        emit rotateChanged();
    }
}

void PolarAlignModel::recordFirst() {
    if (!isSolved(solution_)) return;
    first_ = solution_;
    step_ = 1;
    turned_.reset();
    setStatus(L("赤経軸を 60〜90° ほど回してください（どちら向きでも）"));
    emit rotateChanged();
}

void PolarAlignModel::computeAxis() {
    QJsonObject a;
    if (isSolved(first_) && isSolved(solution_))
        a = takeJson(as_polar_axis(compact(first_.value("wcs").toObject()).constData(),
                                   compact(solution_.value("wcs").toObject()).constData()));
    if (a.value("ok").toDouble() == 0) {
        setStatus(L("軸を求められません。もう少し回してください"));
        return;
    }
    axis_ = QPointF(a.value("x").toDouble(), a.value("y").toDouble());
    axisFromSaved_ = false;
    step_ = 2;
    history_.clear();
    error_ = {};
    const QString key = axisKey();
    if (!key.isEmpty())
        QSettings().setValue(key, QVariantList{axis_->x(), axis_->y(), double(QDateTime::currentSecsSinceEpoch())});
    recomputeError();
    setStatus(L("高度・方位のねじを回して、目標（◎）を軸（＋）に重ねてください"));
    emit rotateChanged();
}

void PolarAlignModel::restart() {
    step_ = 0;
    first_ = {};
    turned_.reset();
    turnedAxis_.reset();
    axis_.reset();
    error_ = {};
    history_.clear();
    setStatus(L("1 枚目：星が写ったら「この向きを記録」"));
    emit rotateChanged();
}

// the axis kept for each camera and size (a polar camera fixed on the mount: no turning next time)
QString PolarAlignModel::axisKey() const {
    if (!camera_ || pictureW_ <= 0) return {};
    QString id = camera_->item().id;
    id.replace(QLatin1Char('/'), QLatin1Char('_'));
    return QStringLiteral("polar/axis/%1_%2x%3").arg(id).arg(pictureW_).arg(pictureH_);
}

QVariantMap PolarAlignModel::savedAxis() const {
    const QString key = axisKey();
    if (key.isEmpty()) return {};
    const QVariantList v = QSettings().value(key).toList();
    if (v.size() < 3) return {};
    return {{"x", v[0].toDouble()},
            {"y", v[1].toDouble()},
            {"date", QLocale().toString(QDateTime::fromSecsSinceEpoch(qint64(v[2].toDouble())), QLocale::ShortFormat)}};
}

void PolarAlignModel::useSavedAxis() {
    const QVariantMap s = savedAxis();
    if (s.isEmpty()) return;
    axis_ = QPointF(s.value("x").toDouble(), s.value("y").toDouble());
    axisFromSaved_ = true;
    step_ = 2;
    history_.clear();
    error_ = {};
    recomputeError();
    setStatus(L("保存した軸の位置を使います。カメラを付け直したときは回転法でやり直してください"));
    emit rotateChanged();
}

// the simulator's RA axis turned (practice)
void PolarAlignModel::simulatorTurn(double degrees) {
    double v = controlValue(QStringLiteral("sim_ra"), 0) + degrees;
    if (v > 180) v -= 360;
    if (v < -180) v += 360;
    setControl(QStringLiteral("sim_ra"), v);
}

QVariantMap PolarAlignModel::errorQuality() const {
    if (error_.isEmpty()) return {};
    const double t = error_.value("total").toDouble();
    if (t < 1) return {{"text", L("とても良い（1′ 未満）")}, {"color", "#34c759"}};
    if (t < 3) return {{"text", L("良い（3′ 未満）")}, {"color", "#34c759"}};
    if (t < 10) return {{"text", L("まずまず（眼視・広角なら十分）")}, {"color", "#ffcc00"}};
    return {{"text", L("もっと合わせましょう")}, {"color", "#ff9500"}};
}

// ---------------------------------------------------------------- drift

void PolarAlignModel::detect(const CoreImage& img, double time) {
    if (detecting_) return;
    detecting_ = true;
    analysisPool_.start([this, img, time] {
        const QJsonObject r = takeJson(as_polar_stars(img.get(), 150));
        QVector<Star> s;
        for (const QJsonValue& v : r.value("stars").toArray()) {
            const QJsonObject o = v.toObject();
            s.push_back({o.value("x").toDouble(), o.value("y").toDouble(), o.value("peak").toDouble(), o.value("fwhm").toDouble()});
        }
        onMain([this, s, time] {
            detecting_ = false;
            stars_ = s;
            tracked(s, time);
            emit driftChanged();
        });
    });
}

void PolarAlignModel::tracked(const QVector<Star>& s, double time) {
    if (s.isEmpty()) {
        lost_ = true;
        return;
    }
    if (!driftStar_) {
        // the brightest unsaturated star not near the edge
        const double w = pictureW_, h = pictureH_;
        const Star* best = nullptr;
        for (const Star& x : s)
            if (x.peak < 0.85 && x.x > w * 0.15 && x.x < w * 0.85 && x.y > h * 0.15 && x.y < h * 0.85) {
                best = &x;
                break;
            }
        if (!best) best = &s.first();
        driftStar_ = QPointF(best->x, best->y);
        return;
    }
    const QPointF p = *driftStar_;
    QVector<double> fw;
    for (const Star& x : s) fw << x.fwhm;
    std::sort(fw.begin(), fw.end());
    const double radius = std::max(12.0, fw[fw.size() / 2] * 4);
    const Star* near = nullptr;
    double best = 1e18;
    for (const Star& x : s) {
        const double d = std::hypot(x.x - p.x(), x.y - p.y());
        if (d < best) {
            best = d;
            near = &x;
        }
    }
    if (!near || best >= radius) {
        lost_ = true;
        return;
    }
    lost_ = false;
    const QPointF q(near->x, near->y);
    driftStar_ = q;
    if (calibrating_ && calStart_) {
        if (std::hypot(q.x() - calStart_->first.x(), q.y() - calStart_->first.y()) >= 40) finishCalibration();
    }
    if (driftStep_ == 2 && trackStart_ && west_) {
        const QPointF north = northVector(*west_);
        const double dx = q.x() - trackStart_->first.x(), dy = q.y() - trackStart_->first.y();
        const double sc = scale();
        track_.push_back({(time - trackStart_->second) / 60, (dx * north.x() + dy * north.y()) * sc,
                          (dx * west_->x() + dy * west_->y()) * sc});
        rate_ = slope(track_);
    }
}

// the image direction of north from that of west (turned 90°; the other way in a mirrored image)
QPointF PolarAlignModel::northVector(const QPointF& w) const {
    return mirrored_ ? QPointF(-w.y(), w.x()) : QPointF(w.y(), -w.x());
}

std::optional<double> PolarAlignModel::slope(const QVector<DriftSample>& t) {
    if (t.size() < 3 || t.last().minutes - t.first().minutes <= 0.25) return std::nullopt;
    double mx = 0, my = 0;
    for (const DriftSample& s : t) {
        mx += s.minutes;
        my += s.dec;
    }
    mx /= t.size();
    my /= t.size();
    double sxy = 0, sxx = 0;
    for (const DriftSample& s : t) {
        sxy += (s.minutes - mx) * (s.dec - my);
        sxx += (s.minutes - mx) * (s.minutes - mx);
    }
    if (sxx <= 0) return std::nullopt;
    return sxy / sxx;
}

// a star chosen by clicking (the nearest detected one)
void PolarAlignModel::pickStar(double x, double y) {
    if (method_ != QLatin1String("drift")) return;
    const Star* near = nullptr;
    double best = 1e18;
    for (const Star& s : stars_) {
        const double d = std::hypot(s.x - x, s.y - y);
        if (d < best) {
            best = d;
            near = &s;
        }
    }
    driftStar_ = near && best < 40 ? QPointF(near->x, near->y) : QPointF(x, y);
    lost_ = false;
    if (driftStep_ == 2) startMeasuring();
    emit driftChanged();
}

void PolarAlignModel::startCalibration() {
    if (!driftStar_) return;
    calibrating_ = true;
    calStart_ = std::make_pair(*driftStar_, nowSeconds());
    driftStep_ = 1;
    if (isSimulator()) setControl(QStringLiteral("sim_track"), 0);
    setStatus(L("追尾を止めてください。星が西へ流れる向きと速さを測ります（自動で終わります）"));
    emit driftChanged();
}

void PolarAlignModel::finishCalibration() {
    if (!calibrating_ || !calStart_ || !driftStar_) return;
    calibrating_ = false;
    if (isSimulator()) setControl(QStringLiteral("sim_track"), 1);
    const QPointF c = calStart_->first, p = *driftStar_;
    const double dx = p.x() - c.x(), dy = p.y() - c.y();
    const double d = std::hypot(dx, dy);
    const double dt = nowSeconds() - calStart_->second;
    if (d < 5 || dt <= 1) {
        setStatus(L("星があまり動きませんでした。追尾を止めて、もう一度測ってください"));
        driftStep_ = 0;
        emit driftChanged();
        return;
    }
    west_ = QPointF(dx / d, dy / d);
    // sidereal: 15.04″ per second at the equator
    measuredScale_ = 15.041 * std::cos(driftDec_ * kPi / 180) * dt / d;
    setStatus(L("向きがわかりました（%@″/px）。追尾をして、星を真ん中に戻してから「測り始める」", QString::number(*measuredScale_, 'f', 2)));
    driftStep_ = 2;
    track_.clear();
    rate_.reset();
    trackStart_.reset();
    emit driftChanged();
}

void PolarAlignModel::startMeasuring() {
    if (!driftStar_ || !west_) return;
    trackStart_ = std::make_pair(*driftStar_, nowSeconds());
    track_.clear();
    rate_.reset();
    setStatus(L("赤緯方向のずれを測っています。2〜5 分ほど待ってください"));
    emit driftChanged();
}

PolarAlignModel::Estimate PolarAlignModel::estimate(const QVector<DriftMeasurement>& m, double latitude) {
    struct Row {
        double a, z, r;
    };
    QVector<Row> rows;
    for (const DriftMeasurement& x : m) {
        double a = 0, z = 0, r = 0;
        as_polar_drift_coefficients(x.hourAngle, x.dec, latitude, &a, &z, &r);
        rows.push_back({a, z, x.rate - r});
    }
    Estimate out;
    if (rows.isEmpty()) return out;
    double saa = 0, saz = 0, szz = 0, sar = 0, szr = 0;
    for (const Row& r : rows) {
        saa += r.a * r.a;
        saz += r.a * r.z;
        szz += r.z * r.z;
        sar += r.a * r.r;
        szr += r.z * r.r;
    }
    const double det = saa * szz - saz * saz;
    if (rows.size() >= 2 && det > 0.02 * std::max(1e-9, saa * szz)) {
        out.alt = (sar * szz - szr * saz) / det;
        out.az = (szr * saa - sar * saz) / det;
        return out;
    }
    const Row& f = rows.first();
    if (std::fabs(f.z) >= std::fabs(f.a)) {
        if (std::fabs(f.z) > 1e-6) out.az = f.r / f.z;
    } else if (std::fabs(f.a) > 1e-6) {
        out.alt = f.r / f.a;
    }
    return out;
}

// the error this drift tells (the larger of the two parts at this hour angle)
QVariantMap PolarAlignModel::driftEstimate() const {
    if (!rate_) return {};
    QVector<DriftMeasurement> m{{driftHA_, driftDec_, *rate_, track_.isEmpty() ? 0 : track_.last().minutes}};
    m += measurements_;
    const Estimate e = estimate(m, Sites::instance().current().latitude);
    QVariantMap out;
    if (e.alt) out["alt"] = *e.alt;
    if (e.az) out["az"] = *e.az;
    return out;
}

double PolarAlignModel::driftRefraction() const {
    double a = 0, z = 0, r = 0;
    as_polar_drift_coefficients(driftHA_, driftDec_, Sites::instance().current().latitude, &a, &z, &r);
    return r;
}

void PolarAlignModel::recordMeasurement() {
    if (!rate_) return;
    measurements_.prepend({driftHA_, driftDec_, *rate_, track_.isEmpty() ? 0 : track_.last().minutes});
    startMeasuring();
}

void PolarAlignModel::clearMeasurements() {
    measurements_.clear();
    emit driftChanged();
}

QVariantList PolarAlignModel::measurements() const {
    QVariantList out;
    for (const DriftMeasurement& m : measurements_)
        out << QVariantMap{{"hourAngle", m.hourAngle}, {"dec", m.dec}, {"rate", m.rate}, {"minutes", m.minutes}};
    return out;
}

QVariantMap PolarAlignModel::recordedEstimate() const {
    if (measurements_.size() < 2) return {};
    const Estimate e = estimate(measurements_, Sites::instance().current().latitude);
    if (!e.alt || !e.az) return {};
    return {{"alt", *e.alt}, {"az", *e.az}};
}

QVariantList PolarAlignModel::stars() const {
    QVariantList out;
    for (int i = 0; i < stars_.size() && i < 80; ++i) out << QVariantMap{{"x", stars_[i].x}, {"y", stars_[i].y}};
    return out;
}

QVariantList PolarAlignModel::track() const {
    QVariantList out;
    for (const DriftSample& s : track_) out << QVariantMap{{"minutes", s.minutes}, {"dec", s.dec}, {"ra", s.ra}};
    return out;
}

void PolarAlignModel::resetDrift() {
    calibrating_ = false;
    calStart_.reset();
    trackStart_.reset();
    driftStep_ = 0;
    track_.clear();
    rate_.reset();
    west_.reset();
    measuredScale_.reset();
    if (isSimulator()) setControl(QStringLiteral("sim_track"), 1);
    setStatus(L("星を選んでください（クリック）"));
    emit driftChanged();
}

void PolarAlignModel::setDriftHA(double v) {
    if (v == driftHA_) return;
    driftHA_ = v;
    emit driftChanged();
}

void PolarAlignModel::setDriftDec(double v) {
    if (v == driftDec_) return;
    driftDec_ = v;
    emit driftChanged();
}

void PolarAlignModel::setMirrored(bool v) {
    if (v == mirrored_) return;
    mirrored_ = v;
    QSettings().setValue(QStringLiteral("polar/mirrored"), v);
    emit driftChanged();
}

void PolarAlignModel::setManualScale(double v) {
    if (v == manualScale_) return;
    manualScale_ = std::max(0.0, v);
    QSettings().setValue(QStringLiteral("polar/scale"), manualScale_);
    emit driftChanged();
}

// the simulator turned to a star field (practice of the drift method)
void PolarAlignModel::simulatorField(double hourAngle) {
    setControl(QStringLiteral("sim_view"), 1);
    setControl(QStringLiteral("sim_ha"), hourAngle);
    setControl(QStringLiteral("sim_dec"), 0);
    setControl(QStringLiteral("sim_fov"), 1.6);
    setControl(QStringLiteral("sim_track"), 1);
    driftHA_ = hourAngle;
    driftDec_ = 0;
    driftStar_.reset();
    resetDrift();
}

void PolarAlignModel::simulatorPole() {
    setControl(QStringLiteral("sim_view"), 0);
    setControl(QStringLiteral("sim_fov"), 11);
    setControl(QStringLiteral("sim_track"), 1);
}

// ---------------------------------------------------------------- angle texts

QString PolarAlignModel::arcmin(double m, bool sign) const {
    const double s = std::fabs(m) * 60;
    const int d = int(s / 3600), mm = int(std::fmod(s, 3600) / 60), ss = int(std::floor(std::fmod(s, 60)));
    const QString prefix = sign ? (m < 0 ? QStringLiteral("−") : QStringLiteral("+")) : QString();
    auto two = [](int v) { return QStringLiteral("%1").arg(v, 2, 10, QLatin1Char('0')); };
    if (d > 0) return prefix + QStringLiteral("%1°%2′").arg(d).arg(two(mm));
    return prefix + QStringLiteral("%1′%2″").arg(mm).arg(two(ss));
}

QString PolarAlignModel::hours(double deg) const {
    double h = deg / 15;
    while (h < 0) h += 24;
    while (h >= 24) h -= 24;
    const int m = int(std::floor((h - std::floor(h)) * 60));
    const int s = int(std::floor((h * 60 - std::floor(h * 60)) * 60));
    return QStringLiteral("%1h %2m %3s").arg(int(h)).arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
}
