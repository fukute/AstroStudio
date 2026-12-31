// A camera whose SDK / driver waits while it reads a frame out, or wants all calls from one thread (COM): every call to
// the device is made on a thread of its own, the app asks for the state meanwhile.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "camera/Camera.hpp"

namespace astro {
namespace cam {

// the exposure as the device's thread sees it
class Exposure {
public:
    virtual ~Exposure() = default;
    virtual bool cancelled() const = 0;
    virtual double elapsed() const = 0;  // seconds since it began
    // waits (the device's idle() is called meanwhile); false: cancelled
    virtual bool wait(double seconds) = 0;
};

class Device {
public:
    virtual ~Device() = default;
    virtual bool open(CameraInfo& info, std::string& error) = 0;  // info: as the list gave it, filled in
    virtual std::vector<Control> controls() = 0;                  // ("exposure": its range)
    virtual bool set(const std::string& id, double value, std::string& error) = 0;
    virtual bool expose(double seconds, bool dark, Exposure& x, Image& out, std::string& error) = 0;
    virtual void idle() {}  // now and then while nothing is asked of it (messages of Windows …)
};

// makes the device on its thread and opens it (nullptr: error)
std::unique_ptr<Camera> openThreaded(const CameraInfo& info, std::function<std::unique_ptr<Device>()> make, std::string& error);

// runs fn on a thread of its own and waits (COM: a clean apartment)
void onOwnThread(const std::function<void()>& fn);

}  // namespace cam
}  // namespace astro
