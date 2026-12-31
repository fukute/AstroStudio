// A camera with ASCOM's camera interface (ICameraV2 / V3): the same properties and methods by COM (AscomCom.cpp: the ASCOM
// drivers of Windows) and over the network (Alpaca.cpp: ASCOM Alpaca, on every system).
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "camera/ThreadedCamera.hpp"
#include "pipeline/Json.hpp"

namespace astro {
namespace cam {

// ImageArray: pixel (x, y) of plane p at bytes[(x * stepX + y * stepY + p * stepPlane) * size of an element]
struct AscomArray {
    enum Type { Int16 = 1, Int32 = 2, Double = 3, Single = 4, UInt64 = 5, Byte = 6, Int64 = 7, UInt16 = 8, UInt32 = 9 };  // (as in Alpaca)
    Type type = Int32;
    int width = 0, height = 0, planes = 1;
    size_t stepX = 0, stepY = 0, stepPlane = 0;  // elements
    std::vector<unsigned char> bytes;
};

class AscomLink {
public:
    virtual ~AscomLink() = default;
    using Arguments = std::vector<std::pair<std::string, Json>>;
    virtual bool get(const std::string& property, Json& value, std::string& error) = 0;
    virtual bool put(const std::string& property, const Json& value, std::string& error) = 0;
    virtual bool call(const std::string& method, const Arguments& arguments, std::string& error) = 0;
    virtual bool image(AscomArray& out, std::string& error) = 0;
    virtual void idle() {}
    virtual double pollSeconds() const { return 0.05; }  // how often ImageReady is asked
};

// false: an array that is not an image
bool ascomImage(const AscomArray& a, double maxAdu, CFAPattern bayer, Image& out);

std::unique_ptr<Device> ascomDevice(std::unique_ptr<AscomLink> link);

}  // namespace cam
}  // namespace astro
