#include "camera.hpp"
#include "renderer.hpp"
#include "scene.hpp"

#include <SDL3/SDL.h>

#include <charconv>
#include <chrono>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
constexpr std::string_view usage =
    "Usage: gltf_viewer <scene.gltf|scene.glb> [options]\n"
    "  --addon FILE           Add a scene at its original coordinates (repeatable).\n"
    "  --addon-at X Y Z FILE  Add a scene with a world-space translation.\n"
    "  --cutout               Render BLEND materials in the preceding add-on as masks.\n"
    "  --camera NAME          Start at a perspective camera in the base scene.\n"
    "  --speed UNITS          Set normal camera speed in world units per second.\n"
    "  --frames N             Exit after N presented frames.\n"
    "  --benchmark          Run a repeatable camera sweep (default: 180 frames).\n"
    "  --capture FILE.bmp   Save the last frame (default: one frame).\n"
    "Click to capture the mouse; Escape to release. Move with WASD,\n"
    "E/Q to rise/descend, Shift to boost, R to reset the view.\n";

struct Options {
    std::filesystem::path path;
    std::vector<SceneLayer> addons;
    std::string_view camera;
    float speed{};
    uint64_t frameLimit{};
    bool benchmark{}, help{};
    std::string capture;
};

float parseFloat(std::string_view text, std::string_view option) {
    float value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value))
        throw std::runtime_error(std::string(option) + " expects a finite number, got " + std::string(text));
    return value;
}

Options parseArgs(int argc, char** argv) {
    Options options;
    bool flags = true;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        auto take = [&]() -> std::string_view {
            if (++i == argc || std::string_view(argv[i]).starts_with("--"))
                throw std::runtime_error("Missing argument to " + std::string(arg));
            return argv[i];
        };
        if (flags && (arg == "--help" || arg == "-h")) { options.help = true; return options; }
        if (flags && arg == "--") { flags = false; continue; }
        if (flags && arg == "--benchmark") options.benchmark = true;
        else if (flags && arg == "--capture") options.capture = take();
        else if (flags && arg == "--frames") {
            const auto count = take();
            const auto [end, error] = std::from_chars(count.data(), count.data() + count.size(), options.frameLimit);
            if (error != std::errc{} || end != count.data() + count.size() || options.frameLimit == 0)
                throw std::runtime_error("--frames expects a positive integer");
        } else if (flags && (arg == "--addon" || arg == "--addon-at")) {
            Vec3 offset{};
            if (arg == "--addon-at") offset = {parseFloat(take(), arg), parseFloat(take(), arg), parseFloat(take(), arg)};
            const auto path = take();
            if (path.empty()) throw std::runtime_error("Add-on path must not be empty");
            options.addons.push_back({path, offset});
        } else if (flags && arg == "--cutout") {
            if (options.addons.empty()) throw std::runtime_error("--cutout must follow --addon or --addon-at");
            options.addons.back().cutout = true;
        } else if (flags && arg == "--camera") {
            options.camera = take();
            if (options.camera.empty()) throw std::runtime_error("--camera expects a camera name");
        } else if (flags && arg == "--speed") {
            options.speed = parseFloat(take(), arg);
            if (options.speed <= 0) throw std::runtime_error("--speed expects a positive number");
        } else if (flags && arg.starts_with('-')) {
            throw std::runtime_error("Unknown option: " + std::string(arg));
        } else if (options.path.empty()) {
            options.path = arg;
        } else {
            throw std::runtime_error("Provide one base scene and use --addon for additional files");
        }
    }
    if (options.path.empty()) throw std::runtime_error("No glTF scene path provided (see --help)");
    if (!options.frameLimit) options.frameLimit = options.benchmark ? 180 : (!options.capture.empty() ? 1 : 0);
    return options;
}

struct Sdl {
    Sdl() {
        if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(std::string("Initialize SDL: ") + SDL_GetError());
    }
    ~Sdl() { SDL_Quit(); }
};

void captureMouse(SDL_Window* window, bool enabled) {
    if (enabled != SDL_GetWindowRelativeMouseMode(window) && !SDL_SetWindowRelativeMouseMode(window, enabled))
        std::cerr << "Warning: SDL relative mouse mode: " << SDL_GetError() << '\n';
}

void run(const Options& options) {
    auto scene = loadComposition(options.path, options.addons);
    const Bounds bounds = scene.bounds;
    std::optional<SceneCamera> startCamera;
    if (!options.camera.empty()) {
        const auto it = std::ranges::find(scene.cameras, options.camera, &SceneCamera::name);
        if (it == scene.cameras.end()) {
            std::string available;
            for (const auto& camera : scene.cameras) available += ' ' + camera.name;
            throw std::runtime_error("No perspective camera named " + std::string(options.camera) +
                                     (available.empty() ? " (none in base scene)" : "; available:" + available));
        }
        startCamera = *it;
    }
    std::cout << "Loaded " << options.path;
    if (!options.addons.empty()) std::cout << " with " << options.addons.size() << " add-on instances";
    std::cout << ": " << scene.draws.size() << " draws, " << scene.primitives.size()
              << " unique primitives, " << scene.textures.size() - 1 << " textures\n";

    const Sdl sdl;
    const auto title = "glTF Viewer - " + options.path.filename().string();
    const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow(title.c_str(), 1280, 720, SDL_WINDOW_VULKAN | (options.benchmark ? 0 : SDL_WINDOW_RESIZABLE) | SDL_WINDOW_HIGH_PIXEL_DENSITY),
        SDL_DestroyWindow);
    if (!window) throw std::runtime_error(std::string("Create SDL window: ") + SDL_GetError());
    const SDL_WindowID id = SDL_GetWindowID(window.get());
    Renderer renderer(window.get(), std::move(scene));
    Camera camera;
    camera.speed = options.speed;
    bool reframe = true;
    uint64_t frames{};
    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    std::vector<double> times;
    auto previous = last;
    for (;;) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
            case SDL_EVENT_QUIT: return;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                if (event.window.windowID == id) return;
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_RESTORED:
                if (event.window.windowID == id) renderer.resize();
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
            case SDL_EVENT_WINDOW_MINIMIZED:
                if (event.window.windowID == id) captureMouse(window.get(), false);
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (event.button.windowID == id && event.button.button == SDL_BUTTON_LEFT) captureMouse(window.get(), true);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (event.motion.windowID == id && SDL_GetWindowRelativeMouseMode(window.get()))
                    camera.look(event.motion.xrel, event.motion.yrel);
                break;
            case SDL_EVENT_KEY_DOWN:
                if (event.key.windowID == id && !event.key.repeat) {
                    if (event.key.scancode == SDL_SCANCODE_ESCAPE) captureMouse(window.get(), false);
                    if (event.key.scancode == SDL_SCANCODE_R) reframe = true;
                }
                break;
            default: break;
            }
        }
        const auto now = Clock::now();
        const float seconds = std::min(0.05f, std::chrono::duration<float>(now - last).count());
        last = now;
        if (!renderer.prepare()) { SDL_Delay(16); continue; }
        if (reframe) {
            if (startCamera) camera.startAt(bounds, *startCamera);
            else camera.frame(bounds, renderer.aspect());
            reframe = false;
        }
        if (SDL_GetWindowRelativeMouseMode(window.get())) {
            const bool* keys = SDL_GetKeyboardState(nullptr);
            auto axis = [](bool pos, bool neg) { return float(pos) - float(neg); };
            camera.move(axis(keys[SDL_SCANCODE_W], keys[SDL_SCANCODE_S]), axis(keys[SDL_SCANCODE_D], keys[SDL_SCANCODE_A]),
                        axis(keys[SDL_SCANCODE_E], keys[SDL_SCANCODE_Q]), seconds,
                        keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]);
        }
        Camera view = camera;
        if (options.benchmark && options.frameLimit > 1) {
            const float phase = 6.2831853f * float(frames) / float(options.frameLimit - 1);
            view.yaw += 0.28f * std::sin(phase);
            view.position = view.position + camera.forward() * (0.25f * (1.0f - std::cos(phase)));
        }
        const bool finalFrame = frames + 1 == options.frameLimit;
        const char* capture = finalFrame && !options.capture.empty() ? options.capture.c_str() : nullptr;
        if (!renderer.draw(view.viewProjection(renderer.aspect()), capture)) continue;
        ++frames;
        if (options.benchmark) {
            const auto presented = Clock::now();
            if (frames > 15 && !finalFrame)
                times.push_back(std::chrono::duration<double, std::milli>(presented - previous).count());
            previous = presented;
            if (finalFrame && !times.empty()) {
                std::ranges::sort(times);
                std::cout << "Benchmark: " << times.size() << " frames, median " << times[times.size()/2]
                          << " ms, p99 " << times[times.size()*99/100] << " ms\n";
            }
        }
        if (finalFrame) return;
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        const auto options = parseArgs(argc, argv);
        if (options.help) { std::cout << usage; return 0; }
        run(options);
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
