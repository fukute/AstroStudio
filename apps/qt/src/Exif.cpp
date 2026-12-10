#include "Exif.h"

#include <QDateTime>
#include <QFile>
#include <QStringList>
#include <QTimeZone>
#include <cstring>

#include "AstroCore.h"

namespace {

// a TIFF structure inside a file (base: the offset of the TIFF header)
class Tiff {
public:
    Tiff(QFile& f, qint64 base) : f_(f), base_(base) {}

    bool header() {
        uint8_t h[8];
        if (!read(0, h, 8)) return false;
        if (h[0] == 'I' && h[1] == 'I') le_ = true;
        else if (h[0] == 'M' && h[1] == 'M') le_ = false;
        else return false;
        // 42 = TIFF; 0x4F52 / 0x5352 = Olympus ORF, 0x55 = Panasonic RW2 (the same structure)
        const uint16_t magic = u16(h + 2);
        if (magic != 42 && magic != 0x4F52 && magic != 0x5352 && magic != 0x55) return false;
        ifd0_ = u32(h + 4);
        return true;
    }
    uint32_t ifd0() const { return ifd0_; }

    // the entries of an IFD: calls fn(tag, type, count, valueOffsetOrInline(4 bytes), offset of those 4 bytes)
    template <typename Fn>
    void entries(uint32_t ifd, Fn fn) {
        uint8_t c[2];
        if (!read(ifd, c, 2)) return;
        const int n = u16(c);
        if (n <= 0 || n > 1000) return;
        std::vector<uint8_t> buf(size_t(n) * 12);
        if (!read(ifd + 2, buf.data(), int(buf.size()))) return;
        for (int i = 0; i < n; ++i) {
            const uint8_t* e = buf.data() + size_t(i) * 12;
            fn(u16(e), u16(e + 2), u32(e + 4), e + 8, ifd + 2 + uint32_t(i) * 12 + 8);
        }
    }

    double rational(uint16_t type, uint32_t count, const uint8_t* value) {
        if (count < 1) return 0;
        if (type == 5 || type == 10) {  // (signed) rational: stored at the offset
            uint8_t r[8];
            if (!read(u32(value), r, 8)) return 0;
            const double num = type == 10 ? double(int32_t(u32(r))) : double(u32(r));
            const double den = type == 10 ? double(int32_t(u32(r + 4))) : double(u32(r + 4));
            return den != 0 ? num / den : 0;
        }
        return integer(type, value);
    }

    double integer(uint16_t type, const uint8_t* value) {
        if (type == 3) return u16(value);
        if (type == 4) return u32(value);
        if (type == 1) return value[0];
        return 0;
    }

    QString ascii(uint32_t count, const uint8_t* value) {
        if (count == 0 || count > 256) return QString();
        QByteArray s(int(count), '\0');
        if (count <= 4) std::memcpy(s.data(), value, count);
        else if (!read(u32(value), reinterpret_cast<uint8_t*>(s.data()), int(count))) return QString();
        return QString::fromLatin1(s.constData()).trimmed();
    }

    uint16_t u16(const uint8_t* p) const { return le_ ? uint16_t(p[0] | p[1] << 8) : uint16_t(p[0] << 8 | p[1]); }
    uint32_t u32(const uint8_t* p) const {
        return le_ ? uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24
                   : uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
    }

private:
    bool read(qint64 offset, uint8_t* out, int n) {
        if (!f_.seek(base_ + offset)) return false;
        return f_.read(reinterpret_cast<char*>(out), n) == n;
    }
    QFile& f_;
    qint64 base_;
    bool le_ = true;
    uint32_t ifd0_ = 0;
};

// the TIFF header of the EXIF of a JPEG (APP1 "Exif\0\0"), -1: none
qint64 jpegExif(QFile& f) {
    uint8_t m[4];
    if (f.read(reinterpret_cast<char*>(m), 2) != 2 || m[0] != 0xFF || m[1] != 0xD8) return -1;
    qint64 pos = 2;
    for (int k = 0; k < 32; ++k) {
        if (!f.seek(pos) || f.read(reinterpret_cast<char*>(m), 4) != 4 || m[0] != 0xFF) return -1;
        const int marker = m[1];
        const int len = m[2] << 8 | m[3];
        if (marker == 0xDA || marker == 0xD9) return -1;  // the image data: no EXIF before it
        if (marker == 0xE1 && len > 8) {
            char id[6];
            if (f.read(id, 6) == 6 && std::memcmp(id, "Exif\0\0", 6) == 0) return pos + 10;
        }
        pos += 2 + len;
    }
    return -1;
}

void readTiff(QFile& f, qint64 base, ShootingInfo& s, QString& date, QString& subsec) {
    Tiff t(f, base);
    if (!t.header()) return;
    uint32_t exif = 0;
    QString dateTime;
    t.entries(t.ifd0(), [&](uint16_t tag, uint16_t type, uint32_t count, const uint8_t* v, uint32_t) {
        if (tag == 0x8769) exif = t.u32(v);
        else if (tag == 0x0132) dateTime = t.ascii(count, v);
        else if (tag == 0x829A && s.shutter <= 0) s.shutter = t.rational(type, count, v);  // (some RAW in IFD0)
        else if (tag == 0x829D && s.aperture <= 0) s.aperture = t.rational(type, count, v);
        else if (tag == 0x8827 && s.iso <= 0) s.iso = t.integer(type, v);
        else if (tag == 0x9003 && date.isEmpty()) date = t.ascii(count, v);
    });
    if (exif) {
        int px = 0, py = 0;
        t.entries(exif, [&](uint16_t tag, uint16_t type, uint32_t count, const uint8_t* v, uint32_t) {
            switch (tag) {
            case 0x829A: s.shutter = t.rational(type, count, v); break;
            case 0x829D: s.aperture = t.rational(type, count, v); break;
            case 0x8827:
                if (s.iso <= 0) s.iso = t.integer(type, v);
                break;
            case 0x8833:  // ISOSpeed (when the ratings say 65535)
                if (s.iso <= 0 || s.iso >= 65535) s.iso = t.integer(type, v);
                break;
            case 0x9003: date = t.ascii(count, v); break;
            case 0x9291: subsec = t.ascii(count, v); break;
            case 0xA002: px = int(t.integer(type, v)); break;
            case 0xA003: py = int(t.integer(type, v)); break;
            default: break;
            }
        });
        if (px > 0 && py > 0) {
            s.width = px;
            s.height = py;
        }
    }
    if (date.isEmpty()) date = dateTime;
}

}  // namespace

double parseShootingTime(const QString& text, const QString& subsec) {
    const QString t = text.trimmed();
    if (t.isEmpty()) return 0;
    QDateTime d;
    for (const char* f : {"yyyy:MM:dd HH:mm:ss", "yyyy-MM-ddTHH:mm:ss.zzz", "yyyy-MM-ddTHH:mm:ss", "yyyy-MM-dd HH:mm:ss"}) {
        d = QDateTime::fromString(t.left(f == QLatin1String("yyyy-MM-ddTHH:mm:ss.zzz") ? 23 : 19), QString::fromLatin1(f));
        if (d.isValid()) break;
    }
    if (!d.isValid()) {
        // FITS: fractions of a second of any length
        const int dot = t.indexOf(QLatin1Char('.'));
        d = QDateTime::fromString(t.left(19), QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
        if (!d.isValid()) return 0;
        if (dot == 19) return double(d.toMSecsSinceEpoch()) / 1000.0 + (QStringLiteral("0") + t.mid(dot)).toDouble();
    }
    double s = double(d.toMSecsSinceEpoch()) / 1000.0;
    bool ok = false;
    const double frac = (QStringLiteral("0.") + subsec.trimmed()).toDouble(&ok);
    if (ok && !subsec.trimmed().isEmpty()) s += frac;
    return s;
}

ShootingInfo readShootingInfo(const QString& path, bool coreFormat) {
    ShootingInfo s;
    QString date, subsec;
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        const qint64 base = jpegExif(f);
        if (base >= 0) readTiff(f, base, s, date, subsec);
        else readTiff(f, 0, s, date, subsec);
        f.close();
    }
    if (coreFormat) {
        // RAW: the size of the EXIF is that of the preview; the core knows the photo
        ASImageInfo info{};
        char err[256] = {0};
        if (as_image_read_header(path.toUtf8().constData(), &info, err, sizeof err) == 1) {
            if (info.width > 0) {
                s.width = info.width;
                s.height = info.height;
            }
            if (s.shutter <= 0 && info.exposure > 0) s.shutter = info.exposure;
            if (s.iso <= 0 && info.iso > 0) s.iso = info.iso;
            if (date.isEmpty() && info.dateObs[0]) date = QString::fromUtf8(info.dateObs);
        }
    }
    s.time = parseShootingTime(date, subsec);
    return s;
}
