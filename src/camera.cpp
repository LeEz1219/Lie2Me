#include "camera.hpp"
#include "media.hpp"
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <libudev.h>
#include <linux/videodev2.h>
#include <numeric>
#include <regex>
#include <sys/ioctl.h>
#include <unistd.h>

namespace sl::camera {
namespace {
bool infrared(const string &label) {
    static const std::regex ir(R"(\b(ir|infra[ -]?red|depth)\b)", std::regex::icase);
    return std::regex_search(label, ir);
}

struct Device {
    int fd;
    explicit Device(const string &path) : fd(::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)) {}
    ~Device() { if (fd >= 0) close(fd); }
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    bool query(unsigned long request, void *value) const {
        int result;
        do {
            result = ioctl(fd, request, value);
        } while (result < 0 && errno == EINTR);
        return result >= 0;
    }

    bool captures() const {
        v4l2_capability caps{};
        if (!query(VIDIOC_QUERYCAP, &caps))
            return false;
        // UVC nodes share card-wide capabilities, so inspect the individual endpoint.
        const uint32_t flags = (caps.capabilities & V4L2_CAP_DEVICE_CAPS) ? caps.device_caps : caps.capabilities;
        return (flags & V4L2_CAP_VIDEO_CAPTURE) && !(flags & (V4L2_CAP_VIDEO_M2M | V4L2_CAP_VIDEO_M2M_MPLANE));
    }

    vector<Mode> modes() const {
        vector<Mode> out;
        v4l2_fmtdesc format{};
        format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        for (; format.index < 64 && query(VIDIOC_ENUM_FMT, &format); ++format.index) {
            v4l2_frmsizeenum size{};
            size.pixel_format = format.pixelformat;
            for (; size.index < 128 && query(VIDIOC_ENUM_FRAMESIZES, &size); ++size.index) {
                if (size.type != V4L2_FRMSIZE_TYPE_DISCRETE)
                    break;
                if (size.discrete.width > 1280 || size.discrete.height > 720)
                    continue;
                v4l2_frmivalenum rate{};
                rate.pixel_format = format.pixelformat;
                rate.width = size.discrete.width;
                rate.height = size.discrete.height;
                for (; rate.index < 128 && query(VIDIOC_ENUM_FRAMEINTERVALS, &rate); ++rate.index) {
                    if (rate.type != V4L2_FRMIVAL_TYPE_DISCRETE)
                        break;
                    out.push_back({format.pixelformat, rate.width, rate.height, rate.discrete.numerator,
                                   rate.discrete.denominator});
                }
            }
        }
        return out;
    }
};

vector<Node> enumerate() {
    std::unique_ptr<udev, decltype(&udev_unref)> context(udev_new(), udev_unref);
    vector<Node> result;
    for (auto &e : fs::directory_iterator("/dev")) {
        auto name = e.path().filename().string();
        if (!name.starts_with("video"))
            continue;
        unsigned id = 0;
        auto end = name.data() + name.size();
        auto parsed = std::from_chars(name.data() + 5, end, id);
        std::error_code error;
        if (parsed.ec != std::errc{} || parsed.ptr != end || !e.is_character_file(error))
            continue;
        string label, caps;
        if (context) {
            std::unique_ptr<udev_device, decltype(&udev_device_unref)> dev(
                udev_device_new_from_subsystem_sysname(context.get(), "video4linux", name.c_str()),
                udev_device_unref);
            if (dev) {
                if (auto v = udev_device_get_property_value(dev.get(), "ID_V4L_CAPABILITIES"))
                    caps = v;
                // The UVC card name can truncate the part distinguishing colour and IR.
                auto usb = udev_device_get_parent_with_subsystem_devtype(dev.get(), "usb", "usb_interface");
                if (auto v = usb ? udev_device_get_sysattr_value(usb, "interface") : nullptr)
                    label = v;
                if (label.empty())
                    if (auto v = udev_device_get_sysattr_value(dev.get(), "name"))
                        label = v;
            }
        }
        if (caps.empty()) {
            // No udev database (e.g. a minimal Linux installation). Query capability
            // flags only. Streaming starts only after the user chooses a camera.
            Device dev(e.path().string());
            if (!dev.captures())
                continue;
            caps = ":capture:";
        }
        result.push_back({id, label.empty() ? "Camera" : label, caps, access(e.path().c_str(), R_OK | W_OK) == 0});
    }
    return result;
}

vector<string> modeFor(const string &path) {
    Device dev(path);
    if (dev.fd < 0) {
        const int code = errno;
        if (code == EACCES || code == EPERM)
            throw runtime_error("Camera access denied for " + path + ". Check camera permissions.");
        if (code == EBUSY)
            throw runtime_error("Camera " + path + " is in use. Close other camera apps and retry.");
        throw runtime_error("Cannot open " + path + ". " + std::strerror(code));
    }
    if (!dev.captures())
        throw runtime_error(path + " does not provide video. Refresh the camera list.");
    return preferred(dev.modes());
}
} // namespace

Json choices(vector<Node> nodes) {
    std::erase_if(nodes, [](const Node &n) { return n.capabilities.find(":capture:") == string::npos; });
    std::sort(nodes.begin(), nodes.end(), [](const Node &a, const Node &b) {
        return std::tuple{!a.accessible, infrared(a.label), a.number} <
               std::tuple{!b.accessible, infrared(b.label), b.number};
    });
    Json result = Json::array();
    for (auto &n : nodes) {
        string id = "video" + std::to_string(n.number);
        result.push_back({{"id", "/dev/" + id},
                          {"name", n.label + " · " + id + (n.accessible ? "" : " · Access denied")}});
    }
    return result;
}

vector<string> preferred(const vector<Mode> &modes) {
    static const std::map<uint32_t, string> formats = {
        {V4L2_PIX_FMT_MJPEG, "mjpeg"}, {V4L2_PIX_FMT_JPEG, "mjpeg"}, {V4L2_PIX_FMT_YUYV, "yuyv422"},
        {V4L2_PIX_FMT_UYVY, "uyvy422"}, {V4L2_PIX_FMT_YUV420, "yuv420p"}, {V4L2_PIX_FMT_NV12, "nv12"},
        {V4L2_PIX_FMT_GREY, "gray"}};
    std::tuple<double, bool, uint32_t, double, bool> best{};
    vector<string> result;
    for (auto m : modes) {
        if (!formats.contains(m.fourcc) || !m.numerator || !m.denominator || !m.width || !m.height ||
            m.width > 1280 || m.height > 720)
            continue;
        const auto &format = formats.at(m.fourcc);
        double fps = double(m.denominator) / m.numerator;
        auto score = std::make_tuple(std::min(fps, 25.), fps <= 30.1, m.width * m.height,
                                     -std::abs(fps - 30.), format == "mjpeg");
        if (score > best) {
            best = score;
            auto factor = std::gcd(m.numerator, m.denominator);
            string rate = std::to_string(m.denominator / factor);
            if (m.numerator != factor)
                rate += "/" + std::to_string(m.numerator / factor);
            result = {"-input_format", format, "-framerate", rate, "-video_size",
                      std::to_string(m.width) + "x" + std::to_string(m.height)};
        }
    }
    return result;
}
} // namespace sl::camera

namespace sl {
Json devices() {
    Json mics = Json::array({{{"name", "System default"}, {"id", "default"}}});
    std::istringstream lines(run_command({"timeout", "3", "pactl", "list", "short", "sources"}, true));
    for (string line; std::getline(lines, line);) {
        std::istringstream row(line);
        string id, name;
        if (row >> id >> name)
            mics.push_back({{"id", name}, {"name", name}});
    }
    return {{"cameras", camera::choices(camera::enumerate())}, {"mics", mics}};
}

Source capture(string cameraId, string mic) {
    Json list = devices();
    Source src;
    src.live = true;
    auto present = [&](const string &k, const string &v) {
        for (auto &item : list.at(k))
            if (item.at("id") == v)
                return true;
        return false;
    };
    if (!cameraId.empty()) {
        if (list.at("cameras").empty())
            throw runtime_error("No video capture device found. Connect a camera and refresh devices.");
        if (cameraId == "auto")
            cameraId = list.at("cameras").front().at("id").get<string>();
        if (!present("cameras", cameraId))
            throw runtime_error(cameraId + " is not an available video input. Choose a camera from --check.");
        auto mode = camera::modeFor(cameraId);
        src.vi = 0;
        src.camera = {"-f", "v4l2"};
        src.camera.insert(src.camera.end(), mode.begin(), mode.end());
        src.camera.insert(src.camera.end(), {"-i", cameraId});
        if (!mode.empty())
            src.fallback = {"-f", "v4l2", "-i", cameraId};
    }
    if (!mic.empty()) {
        if (!present("mics", mic))
            throw runtime_error("Microphone unavailable.");
        src.ai = 0;
        src.mic = {"-f", "pulse", "-i", mic};
    }
    src.select(true, true);
    src.title = cameraId.empty() ? "Microphone" : mic.empty() ? "Camera" : "Camera + microphone";
    return src;
}
} // namespace sl
