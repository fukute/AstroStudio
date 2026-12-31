#include "VideoWriter.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QThread>
#include <QtCore/qtcore-config.h>
#if QT_CONFIG(process)
#include <QProcess>  // (no processes on iOS: no ffmpeg there)
#endif
#include <QStandardPaths>
#include <vector>

#include "I18n.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#endif

#ifdef Q_OS_ANDROID
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>
#include <unistd.h>

#include <algorithm>
#endif

namespace {

// ---------------------------------------------------------------- numbered images

class ImageSequenceWriter : public FrameWriter {
public:
    ImageSequenceWriter(const QString& path, const QString& format, double quality)
        : format_(format), quality_(quality) {
        const QFileInfo fi(path);
        folder_ = fi.absolutePath();
        name_ = fi.completeBaseName().isEmpty() ? fi.fileName() : fi.completeBaseName();
    }
    bool append(const CoreImage& image, int index, QString* error) override {
        const QString ext = format_ == QLatin1String("tiff16") ? "tif" : format_ == QLatin1String("png") ? "png" : "jpg";
        const QString file = QDir(folder_).filePath(QStringLiteral("%1_%2.%3").arg(name_).arg(index + 1, 5, 10, QLatin1Char('0')).arg(ext));
        if (format_ == QLatin1String("tiff16")) {
            char err[512] = {0};
            if (as_image_save_tiff(image.get(), file.toUtf8().constData(), 16, 0, err, sizeof err) == 1) return true;
            *error = QString::fromUtf8(err);
            return false;
        }
        ASImageInfo i{};
        as_image_get_info(image.get(), &i);
        QImage q(i.width, i.height, QImage::Format_ARGB32);
        if (as_image_get_bgra8(image.get(), q.bits(), int(q.bytesPerLine())) != 1) {
            *error = L("画像を作れません");
            return false;
        }
        const QImage rgb = q.convertToFormat(QImage::Format_RGB888);
        if (!rgb.save(file, ext == QLatin1String("png") ? "PNG" : "JPG", ext == QLatin1String("png") ? -1 : int(quality_ * 100))) {
            *error = L("書き込めません: ") + file;
            return false;
        }
        return true;
    }
    bool finish(QString*) override { return true; }
    void cancel() override {}

private:
    QString format_, folder_, name_;
    double quality_;
};

#if QT_CONFIG(process)
// ---------------------------------------------------------------- ffmpeg (raw frames into its input)

class FfmpegWriter : public FrameWriter {
public:
    bool start(const QString& exe, const QString& path, const TLOutput& o, QSize size, QString* error) {
        size_ = size;
        const QString f = o.format;
        tenBit_ = f.startsWith(QLatin1String("hevc10")) || f.startsWith(QLatin1String("prores"));
        const auto rate = TLVideo::rate(o);
        QStringList args = {"-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo",
                            "-pix_fmt", tenBit_ ? "p010le" : "bgra", "-s",
                            QStringLiteral("%1x%2").arg(size.width()).arg(size.height()), "-r",
                            QStringLiteral("%1/%2").arg(rate.scale).arg(rate.duration), "-i", "-"};
        const long bits = TLVideo::bitrate(o, size.width(), size.height(), rate.fps, f == QLatin1String("h264") ? 1.0 : 0.6);
        // The encoder's memory: with its defaults (threads from the cores, 40 frames looked ahead) x264 took 2.3 GB at
        // 4K on 8 threads, x265 1.4 GB, next to the frames being processed (8 GB computers ran short of memory). Four
        // threads and 10 frames looked ahead: 1.0 / 1.2 GB, as fast (the frames, not the encoder, set the pace).
        const QString threads = QString::number(std::max(1, std::min(4, QThread::idealThreadCount())));
        if (f == QLatin1String("h264")) {
            args << "-c:v" << "libx264" << "-pix_fmt" << "yuv420p" << "-b:v" << QString::number(bits) << "-g"
                 << QString::number(std::max(1, int(rate.fps * 2))) << "-threads" << threads << "-rc-lookahead" << "10";
        } else if (f.startsWith(QLatin1String("hevc"))) {
            args << "-c:v" << "libx265" << "-pix_fmt" << (tenBit_ ? "yuv420p10le" : "yuv420p") << "-b:v" << QString::number(bits)
                 << "-x265-params" << QStringLiteral("log-level=error:pools=%1:frame-threads=2:rc-lookahead=10").arg(threads)
                 << "-tag:v" << "hvc1";
        } else if (f.startsWith(QLatin1String("prores"))) {
            const QString profile = f == QLatin1String("prores422") ? "2" : f == QLatin1String("prores4444") ? "4" : "3";
            args << "-c:v" << "prores_ks" << "-profile:v" << profile << "-pix_fmt"
                 << (f == QLatin1String("prores4444") ? "yuv444p10le" : "yuv422p10le") << "-vendor" << "apl0";
        }
        args << "-color_primaries" << "bt709" << "-color_trc" << "bt709" << "-colorspace" << "bt709";
        if (path.endsWith(QLatin1String(".mp4"), Qt::CaseInsensitive)) args << "-movflags" << "+faststart";
        args << path;
        proc_.setProgram(exe);
        proc_.setArguments(args);
        proc_.setProcessChannelMode(QProcess::SeparateChannels);
        proc_.start();
        if (!proc_.waitForStarted(10000)) {
            *error = L("ffmpeg を起動できません: ") + proc_.errorString();
            return false;
        }
        return true;
    }
    bool append(const CoreImage& image, int, QString* error) override {
        const int w = size_.width(), h = size_.height();
        QByteArray frame;
        bool ok;
        if (tenBit_) {
            const int uvRows = (h + 1) / 2;
            frame.resize(w * 2 * h + w * 2 * uvRows);
            auto* y = reinterpret_cast<uint8_t*>(frame.data());
            ok = as_image_get_yuv420_10(image.get(), y, w * 2, y + w * 2 * h, w * 2, 0) == 1;
        } else {
            frame.resize(w * 4 * h);
            ok = as_image_get_bgra8(image.get(), reinterpret_cast<uint8_t*>(frame.data()), w * 4) == 1;
        }
        if (!ok) {
            *error = L("フレームを書き込めません");
            return false;
        }
        qint64 done = 0;
        while (done < frame.size()) {
            const qint64 n = proc_.write(frame.constData() + done, frame.size() - done);
            if (n < 0) break;
            done += n;
            proc_.waitForBytesWritten(-1);
        }
        if (done < frame.size() || proc_.state() != QProcess::Running) {
            *error = L("ffmpeg が止まりました: ") + QString::fromUtf8(proc_.readAllStandardError()).trimmed();
            return false;
        }
        return true;
    }
    bool finish(QString* error) override {
        proc_.closeWriteChannel();
        proc_.waitForFinished(-1);
        if (proc_.exitStatus() != QProcess::NormalExit || proc_.exitCode() != 0) {
            *error = L("ffmpeg のエラー: ") + QString::fromUtf8(proc_.readAllStandardError()).trimmed();
            return false;
        }
        return true;
    }
    void cancel() override {
        proc_.kill();
        proc_.waitForFinished(3000);
    }

private:
    QProcess proc_;
    QSize size_;
    bool tenBit_ = false;
};
#endif  // QT_CONFIG(process)

#ifdef _WIN32
// ---------------------------------------------------------------- Media Foundation (Windows)

template <typename T>
void release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

class MediaFoundationWriter : public FrameWriter {
public:
    ~MediaFoundationWriter() override {
        release(writer_);
        if (started_) MFShutdown();
        if (com_) CoUninitialize();
    }

    bool start(const QString& path, const TLOutput& o, QSize size, QString* error) {
        size_ = size;
        tenBit_ = o.format == QLatin1String("hevc10");
        const bool hevc = o.format.startsWith(QLatin1String("hevc"));
        const auto rate = TLVideo::rate(o);
        scale_ = rate.scale;
        duration_ = rate.duration;
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        com_ = SUCCEEDED(co);
        HRESULT hr = MFStartup(MF_VERSION);
        if (FAILED(hr)) return fail(error, L("Media Foundation を使えません"), hr);
        started_ = true;
        QFile::remove(path);

        IMFAttributes* attrs = nullptr;
        MFCreateAttributes(&attrs, 2);
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);  // the encoder of the graphics card
        attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
        const std::wstring wpath = QDir::toNativeSeparators(path).toStdWString();
        hr = MFCreateSinkWriterFromURL(wpath.c_str(), nullptr, attrs, &writer_);
        release(attrs);
        if (FAILED(hr)) return fail(error, L("動画ファイルを作れません"), hr);

        const UINT32 w = UINT32(size.width()), h = UINT32(size.height());
        IMFMediaType* out = nullptr;
        MFCreateMediaType(&out);
        out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        out->SetGUID(MF_MT_SUBTYPE, hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
        out->SetUINT32(MF_MT_AVG_BITRATE,
                       UINT32(std::min<long>(TLVideo::bitrate(o, int(w), int(h), rate.fps, hevc ? 0.6 : 1.0), 0x7FFFFFFF)));
        out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(out, MF_MT_FRAME_SIZE, w, h);
        MFSetAttributeRatio(out, MF_MT_FRAME_RATE, UINT32(rate.scale), UINT32(rate.duration));
        MFSetAttributeRatio(out, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (tenBit_) out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH265VProfile_Main_420_10);
        else if (!hevc) out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        out->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        out->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        out->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        hr = writer_->AddStream(out, &stream_);
        release(out);
        if (FAILED(hr))
            return fail(error, hevc ? L("HEVC の動画を作れません（Windows の「HEVC ビデオ拡張機能」か、HEVC に対応したグラフィックカードが必要です）")
                                    : L("この大きさの動画は作れません"), hr);

        IMFMediaType* in = nullptr;
        MFCreateMediaType(&in);
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        in->SetGUID(MF_MT_SUBTYPE, tenBit_ ? MFVideoFormat_P010 : MFVideoFormat_RGB32);
        in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(in, MF_MT_FRAME_SIZE, w, h);
        MFSetAttributeRatio(in, MF_MT_FRAME_RATE, UINT32(rate.scale), UINT32(rate.duration));
        MFSetAttributeRatio(in, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (!tenBit_) in->SetUINT32(MF_MT_DEFAULT_STRIDE, w * 4);  // top-down rows
        hr = writer_->SetInputMediaType(stream_, in, nullptr);
        release(in);
        if (FAILED(hr))
            return fail(error, tenBit_ ? L("この PC では HEVC 10 bit の動画を作れません。HEVC（8 bit）か連番 TIFF を選んでください")
                                       : L("動画の入力の形式を設定できません"), hr);
        hr = writer_->BeginWriting();
        if (FAILED(hr)) return fail(error, L("動画を書き始められません"), hr);
        return true;
    }

    bool append(const CoreImage& image, int index, QString* error) override {
        const int w = size_.width(), h = size_.height();
        const DWORD bytes = tenBit_ ? DWORD(w * 2 * h + w * 2 * ((h + 1) / 2)) : DWORD(w * 4 * h);
        IMFMediaBuffer* buffer = nullptr;
        HRESULT hr = MFCreateMemoryBuffer(bytes, &buffer);
        if (FAILED(hr)) return fail(error, L("動画のバッファを作れません"), hr);
        BYTE* data = nullptr;
        buffer->Lock(&data, nullptr, nullptr);
        const bool ok = tenBit_ ? as_image_get_yuv420_10(image.get(), data, w * 2, data + w * 2 * h, w * 2, 0) == 1
                                : as_image_get_bgra8(image.get(), data, w * 4) == 1;
        buffer->Unlock();
        if (!ok) {
            release(buffer);
            *error = L("フレームを書き込めません");
            return false;
        }
        buffer->SetCurrentLength(bytes);
        IMFSample* sample = nullptr;
        MFCreateSample(&sample);
        sample->AddBuffer(buffer);
        // 100 ns units
        const LONGLONG t = LONGLONG(double(index) * double(duration_) * 1e7 / double(scale_) + 0.5);
        const LONGLONG d = LONGLONG(double(duration_) * 1e7 / double(scale_) + 0.5);
        sample->SetSampleTime(t);
        sample->SetSampleDuration(d);
        hr = writer_->WriteSample(stream_, sample);
        release(sample);
        release(buffer);
        if (FAILED(hr)) return fail(error, L("フレームを書き込めません"), hr);
        return true;
    }

    bool finish(QString* error) override {
        const HRESULT hr = writer_->Finalize();
        release(writer_);
        if (FAILED(hr)) return fail(error, L("動画を完成できませんでした"), hr);
        return true;
    }

    void cancel() override { release(writer_); }

private:
    static bool fail(QString* error, const QString& text, HRESULT hr) {
        *error = text + QStringLiteral(" (0x%1)").arg(quint32(hr), 8, 16, QLatin1Char('0'));
        return false;
    }
    IMFSinkWriter* writer_ = nullptr;
    DWORD stream_ = 0;
    QSize size_;
    bool tenBit_ = false;
    int scale_ = 30000;
    qint64 duration_ = 1000;
    bool started_ = false;
    bool com_ = false;
};
#endif

#ifdef Q_OS_ANDROID
// An encoder of the phone set up for this size (null: it has none). A bit rate that is too high for it is lowered.
// Frames in NV12, for 10 bit in P010 (Android 13 and a chip that has it); BT.709, limited range.
AMediaCodec* openEncoder(bool hevc, bool tenBit, int width, int height, double fps, long bitrate) {
    const char* mime = hevc ? "video/hevc" : "video/avc";
    // the encoder of the chip, then Android's own
    const char* software = hevc ? "c2.android.hevc.encoder" : "c2.android.avc.encoder";
    for (int own = 0; own < (tenBit ? 1 : 2); ++own)
        for (int half = 0; half < 4; ++half) {
            AMediaCodec* codec = own ? AMediaCodec_createCodecByName(software) : AMediaCodec_createEncoderByType(mime);
            if (!codec) break;
            AMediaFormat* f = AMediaFormat_new();
            AMediaFormat_setString(f, "mime", mime);
            AMediaFormat_setInt32(f, "width", width);
            AMediaFormat_setInt32(f, "height", height);
            AMediaFormat_setInt32(f, "color-format", tenBit ? 54 : 21);  // COLOR_FormatYUVP010, COLOR_FormatYUV420SemiPlanar
            if (tenBit) AMediaFormat_setInt32(f, "profile", 2);          // HEVCProfileMain10
            AMediaFormat_setInt32(f, "bitrate", int32_t(std::min<long>(bitrate >> half, 0x7FFFFFFF)));
            AMediaFormat_setInt32(f, "frame-rate", std::max(1, int(fps + 0.5)));
            AMediaFormat_setInt32(f, "i-frame-interval", 1);
            AMediaFormat_setInt32(f, "color-standard", 1);  // BT.709
            AMediaFormat_setInt32(f, "color-transfer", 3);  // SDR video
            AMediaFormat_setInt32(f, "color-range", 2);     // limited
            const bool ok = AMediaCodec_configure(codec, f, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE) == AMEDIA_OK &&
                            AMediaCodec_start(codec) == AMEDIA_OK;
            AMediaFormat_delete(f);
            if (ok) return codec;
            AMediaCodec_delete(codec);
        }
    return nullptr;
}

// whether the phone can make HEVC with 10 bit (asked once)
bool encodesTenBit() {
    static const bool yes = [] {
        AMediaCodec* c = openEncoder(true, true, 1920, 1080, 30, 20000000);
        if (!c) return false;
        AMediaCodec_stop(c);
        AMediaCodec_delete(c);
        return true;
    }();
    return yes;
}

// MP4 / MOV with the encoders of the phone (MediaCodec)
class MediaCodecWriter : public FrameWriter {
public:
    ~MediaCodecWriter() override { close(); }

    bool start(const QString& path, const TLOutput& o, QSize size, QString* error) {
        size_ = size;
        path_ = path;
        const bool hevc = o.format.startsWith(QLatin1String("hevc"));
        tenBit_ = o.format.startsWith(QLatin1String("hevc10"));
        const auto rate = TLVideo::rate(o);
        scale_ = rate.scale;
        duration_ = rate.duration;
        codec_ = openEncoder(hevc, tenBit_, size.width(), size.height(), rate.fps,
                             TLVideo::bitrate(o, size.width(), size.height(), rate.fps, hevc ? 0.6 : 1.0));
        if (!codec_) {
            *error = L("この端末では、この大きさの動画を作れません（%@×%@）。出力の大きさを小さくするか、H.264 を選んでください", size.width(), size.height());
            return false;
        }
        // where the encoder wants the rows
        stride_ = size.width() * (tenBit_ ? 2 : 1);  // (bytes)
        rows_ = size.height();
        if (AMediaFormat* in = AMediaCodec_getInputFormat(codec_)) {
            int32_t v = 0;
            if (AMediaFormat_getInt32(in, "stride", &v) && v >= stride_) stride_ = v;
            if (AMediaFormat_getInt32(in, "slice-height", &v) && v >= rows_) rows_ = v;
            AMediaFormat_delete(in);
        }
        fd_ = ::open(QFile::encodeName(path).constData(), O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (fd_ >= 0) muxer_ = AMediaMuxer_new(fd_, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4);
        if (!muxer_) {
            *error = L("動画ファイルを作れません");
            return false;
        }
        return true;
    }

    bool append(const CoreImage& image, int index, QString* error) override {
        const int w = size_.width(), h = size_.height();
        if (!tenBit_) {
            pixels_.resize(size_t(w) * size_t(h) * 4);
            if (as_image_get_bgra8(image.get(), pixels_.data(), w * 4) != 1) return fail(error);
        }
        ssize_t slot = -1;
        if (!inputSlot(slot, error)) return false;
        size_t room = 0;
        uint8_t* data = AMediaCodec_getInputBuffer(codec_, size_t(slot), &room);
        const size_t bytes = size_t(stride_) * size_t(rows_) + size_t(stride_) * size_t(h / 2);
        const size_t slack = size_t(stride_ - w * (tenBit_ ? 2 : 1));  // (the end of the last row may be missing)
        if (!data || room + slack < bytes) return fail(error);
        if (tenBit_) {
            // (the last row is only written as far as the picture goes)
            if (as_image_get_yuv420_10(image.get(), data, stride_, data + size_t(stride_) * size_t(rows_), stride_, 0) != 1) return fail(error);
        } else {
            toNv12(data, w, h);
        }
        if (AMediaCodec_queueInputBuffer(codec_, size_t(slot), 0, std::min(room, bytes), timeOf(index), 0) != AMEDIA_OK) return fail(error);
        last_ = index;
        return drain(false, error);
    }

    bool finish(QString* error) override {
        ssize_t slot = -1;
        if (!inputSlot(slot, error)) return false;
        AMediaCodec_queueInputBuffer(codec_, size_t(slot), 0, 0, timeOf(last_ + 1), AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
        if (!drain(true, error)) return false;
        const bool ok = track_ >= 0 && AMediaMuxer_stop(muxer_) == AMEDIA_OK;
        track_ = -1;
        close();
        if (!ok) *error = L("動画を完成できませんでした");
        return ok;
    }

    void cancel() override {
        close();
        QFile::remove(path_);
    }

private:
    static bool fail(QString* error) {
        *error = L("フレームを書き込めません");
        return false;
    }
    uint64_t timeOf(int index) const { return uint64_t(double(index) * double(duration_) * 1e6 / double(scale_) + 0.5); }

    // a free input buffer (the encoder gives one back once its output is taken); 20 s without one: it hangs
    bool inputSlot(ssize_t& slot, QString* error) {
        for (int i = 0; i < 1000; ++i) {
            slot = AMediaCodec_dequeueInputBuffer(codec_, 20000);
            if (slot >= 0) return true;
            if (slot != AMEDIACODEC_INFO_TRY_AGAIN_LATER) break;
            if (!drain(false, error)) return false;
        }
        return fail(error);
    }

    // the encoded frames into the file; toEnd: until the last one
    bool drain(bool toEnd, QString* error) {
        for (int idle = 0; idle < 1000;) {
            AMediaCodecBufferInfo info{};
            const ssize_t out = AMediaCodec_dequeueOutputBuffer(codec_, &info, toEnd ? 20000 : 0);
            if (out == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
                if (!toEnd) return true;
                ++idle;
                continue;
            }
            if (out == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat* f = AMediaCodec_getOutputFormat(codec_);
                track_ = AMediaMuxer_addTrack(muxer_, f);
                AMediaFormat_delete(f);
                if (track_ < 0 || AMediaMuxer_start(muxer_) != AMEDIA_OK) return fail(error);
                continue;
            }
            if (out == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
            if (out < 0) return fail(error);
            idle = 0;
            size_t n = 0;
            const uint8_t* data = AMediaCodec_getOutputBuffer(codec_, size_t(out), &n);
            bool ok = true;
            // (the codec's configuration is in the track's format)
            if (data && info.size > 0 && !(info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG))
                ok = track_ >= 0 && AMediaMuxer_writeSampleData(muxer_, size_t(track_), data, &info) == AMEDIA_OK;
            const bool end = info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM;
            AMediaCodec_releaseOutputBuffer(codec_, size_t(out), false);
            if (!ok) return fail(error);
            if (end) return true;
        }
        return fail(error);
    }

    void toNv12(uint8_t* data, int w, int h) const {
        uint8_t* uv = data + size_t(stride_) * size_t(rows_);
        for (int y = 0; y < h; ++y) {
            const uint8_t* p = pixels_.data() + size_t(y) * size_t(w) * 4;
            uint8_t* o = data + size_t(y) * size_t(stride_);
            for (int x = 0; x < w; ++x, p += 4) o[x] = uint8_t((1048576 + 32768 + 11966 * p[2] + 40254 * p[1] + 4064 * p[0]) >> 16);
        }
        for (int y = 0; y + 1 < h; y += 2) {
            const uint8_t* p = pixels_.data() + size_t(y) * size_t(w) * 4;
            const uint8_t* q = p + size_t(w) * 4;
            uint8_t* o = uv + size_t(y / 2) * size_t(stride_);
            for (int x = 0; x + 1 < w; x += 2, p += 8, q += 8) {
                const int b = p[0] + p[4] + q[0] + q[4], g = p[1] + p[5] + q[1] + q[5], r = p[2] + p[6] + q[2] + q[6];
                o[x] = uint8_t((33554432 + 131072 - 6596 * r - 22189 * g + 28785 * b) >> 18);
                o[x + 1] = uint8_t((33554432 + 131072 + 28785 * r - 26145 * g - 2640 * b) >> 18);
            }
        }
    }

    void close() {
        if (codec_) {
            AMediaCodec_stop(codec_);
            AMediaCodec_delete(codec_);
            codec_ = nullptr;
        }
        if (muxer_) AMediaMuxer_delete(muxer_);
        muxer_ = nullptr;
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }

    AMediaCodec* codec_ = nullptr;
    AMediaMuxer* muxer_ = nullptr;
    ssize_t track_ = -1;
    int fd_ = -1, stride_ = 0, rows_ = 0, last_ = -1;
    QSize size_;
    QString path_;
    bool tenBit_ = false;
    int scale_ = 30000;
    qint64 duration_ = 1000;
    std::vector<uint8_t> pixels_;
};
#endif

bool viaMediaFoundation(const QString& f) {
#ifdef _WIN32
    return f == QLatin1String("h264") || f == QLatin1String("hevc") || f == QLatin1String("hevc10");
#else
    Q_UNUSED(f);
    return false;
#endif
}

}  // namespace

QString ffmpegPath() {
#if !QT_CONFIG(process)
    return QString();
#endif
    const QString local = QDir(QCoreApplication::applicationDirPath()).filePath(
#ifdef _WIN32
        QStringLiteral("ffmpeg.exe")
#else
        QStringLiteral("ffmpeg")
#endif
    );
    if (QFileInfo(local).isExecutable()) return local;
    return QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
}

QString formatUnavailable(const QString& format) {
    if (!TLVideo::format(format).video || viaMediaFoundation(format)) return QString();
#ifdef Q_OS_ANDROID
    // (MOV: the same file as MP4 with the name editing programs of the Mac look for)
    if (format == QLatin1String("h264") || format == QLatin1String("hevc") || format == QLatin1String("hevcmov")) return QString();
    if (format.startsWith(QLatin1String("hevc10"))) {
        if (encodesTenBit()) return QString();
        return L("この端末には HEVC 10 bit の動画を作る機能がありません。HEVC（8 bit）か連番 TIFF を選んでください");
    }
    return L("この形式は Android では書き出せません。MP4・MOV（H.264・HEVC）か連番画像を選んでください");
#endif
    if (!ffmpegPath().isEmpty()) return QString();
#ifdef _WIN32
    return L("この形式には ffmpeg が必要です（ffmpeg.exe を PATH の通った場所か AstroStudio.exe と同じフォルダに置いてください）。MP4（H.264・HEVC）は Windows の機能で作れます");
#else
    return L("動画の書き出しには ffmpeg が必要です（例：sudo apt install ffmpeg）。連番画像はそのまま書き出せます");
#endif
}

std::unique_ptr<FrameWriter> makeFrameWriter(const QString& path, const TLOutput& output, QSize size, QString* error) {
    const TLVideo::Format f = TLVideo::format(output.format);
    if (!f.video) return std::make_unique<ImageSequenceWriter>(path, output.format, output.quality / 100);
#ifdef _WIN32
    if (viaMediaFoundation(output.format)) {
        auto w = std::make_unique<MediaFoundationWriter>();
        if (!w->start(path, output, size, error)) return nullptr;
        return w;
    }
#endif
#ifdef Q_OS_ANDROID
    if (const QString no = formatUnavailable(output.format); !no.isEmpty()) {
        *error = no;
        return nullptr;
    }
    auto w = std::make_unique<MediaCodecWriter>();
    if (!w->start(path, output, size, error)) {
        w->cancel();
        return nullptr;
    }
    return w;
#elif QT_CONFIG(process)
    const QString exe = ffmpegPath();
    if (exe.isEmpty()) {
        *error = formatUnavailable(output.format);
        return nullptr;
    }
    auto w = std::make_unique<FfmpegWriter>();
    if (!w->start(exe, path, output, size, error)) return nullptr;
    return w;
#else
    Q_UNUSED(size);
    *error = L("この端末では動画を書き出せません。連番画像で書き出してください");
    return nullptr;
#endif
}
