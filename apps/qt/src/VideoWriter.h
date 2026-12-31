// Writing the frames of a time-lapse: numbered images (TIFF 16 bit, PNG, JPEG) everywhere; MP4 (H.264,
// HEVC, HEVC 10 bit) with Media Foundation on Windows (the encoders of Windows and the graphics card), and with MediaCodec on
// Android (H.264, HEVC, 10 bit where the phone has it);
// MOV, ProRes and video on Linux through ffmpeg when it is installed (in the PATH or next to the app).
#pragma once

#include <QSize>
#include <QString>
#include <memory>

#include "CoreBridge.h"
#include "TimelapseCore.h"

class FrameWriter {
public:
    virtual ~FrameWriter() = default;
    virtual bool append(const CoreImage& image, int index, QString* error) = 0;
    virtual bool finish(QString* error) = 0;
    virtual void cancel() = 0;
};

// path: the video file, or for numbered images the first name (name_00001.ext …)
std::unique_ptr<FrameWriter> makeFrameWriter(const QString& path, const TLOutput& output, QSize size, QString* error);

// whether this computer can write the format ("" = yes, otherwise why not)
QString formatUnavailable(const QString& format);
QString ffmpegPath();
