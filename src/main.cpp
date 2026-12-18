#include "camera.hpp"
#include "renderer.hpp"
#include "scene.hpp"
#include "ui.hpp"
#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <SDL3/SDL.h>

#include <charconv>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
constexpr std::string_view usage =
    "Usage: gltf_viewer <scene.gltf|scene.glb> [options]\n"
    "  --addon FILE           Add a scene at its original coordinates (repeatable).\n"
    "  --addon-at X Y Z FILE  Add a scene with a world-space translation.\n"
    "  --addon-place X Y Z YAW SCALE FILE\n"
    "                         Place the asset's bounds bottom center at X Y Z.\n"
    "                         YAW is in degrees about +Y; SCALE is positive and uniform.\n"
    "  --cutout               Render BLEND materials in the preceding add-on as masks.\n"
    "  --camera NAME          Start at a perspective camera in the base scene.\n"
    "  --speed UNITS          Set normal camera speed in world units per second.\n"
    "  --frames N             Exit after N presented frames.\n"
    "  --sponza-lamps         Use the base scene's named Sponza lamp markers.\n"
    "  --texture-size N       Maximum texture dimension (default: 2048).\n"
    "  --cook-assets DIR      Build full-resolution KTX2 texture cache, then exit.\n"
    "  --asset-cache DIR      Read cooked textures, falling back to source images.\n"
    "  --no-asset-cache       Ignore a cache supplied by a launch script.\n"
    "  --preset NAME          Daylight, Sunset or Night. F1 panel; F3 stats.\n"
    "  --size WIDTHxHEIGHT    Requested window size (default: 1280x720).\n"
    "  --benchmark            Run a repeatable camera sweep (default: 180 frames).\n"
    "  --capture FILE.bmp     Save the last frame (default: one frame).\n"
    "Click to capture the mouse; Escape to release. Move with WASD,\n"
    "E/Q to rise/descend, Shift to boost, R to reset the view.\n";

struct Options {
    std::filesystem::path path;
    AssetCache cache;
    std::vector<SceneLayer> addons;
    std::string_view camera;
    float speed{};
    uint64_t frameLimit{};
    bool benchmark{}, sponzaLamps{}, help{};
    uint32_t maxSize{2048};
    int preset{}, width{1280}, height{720};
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
        else if (flags && arg == "--sponza-lamps") options.sponzaLamps = true;
        else if (flags && (arg == "--asset-cache" || arg == "--cook-assets")) {
            options.cache = {take(),arg == "--cook-assets"};
            if (options.cache.directory.empty()) throw std::runtime_error("Expected a cache directory");
        } else if (flags && arg == "--no-asset-cache") options.cache = {};
        else if (flags && arg == "--capture") options.capture = take();
        else if (flags && arg == "--size") {
            const auto size = take();
            const auto end = size.data()+size.size();
            const auto w = std::from_chars(size.data(),end,options.width);
            if (w.ec != std::errc{} || w.ptr == end || *w.ptr != 'x') throw std::runtime_error("Expected WIDTHxHEIGHT");
            const auto h = std::from_chars(w.ptr+1,end,options.height);
            if (h.ec != std::errc{} || h.ptr != end || options.width <= 0 || options.height <= 0)
                throw std::runtime_error("Expected positive WIDTHxHEIGHT");
        } else if (flags && arg == "--preset") {
            const auto name = take();
            auto it = std::ranges::find(presetNames, name);
            if (it == std::end(presetNames)) throw std::runtime_error("Expected Daylight, Sunset or Night");
            options.preset = int(it - presetNames);
        } else if (flags && arg == "--texture-size") {
            const auto n = take();
            const auto [end, error] = std::from_chars(n.data(), n.data()+n.size(), options.maxSize);
            if (error != std::errc{} || end != n.data()+n.size() || !options.maxSize || options.maxSize > 16384)
                throw std::runtime_error("Expected texture size in [1, 16384]");
        } else if (flags && arg == "--frames") {
            const auto count = take();
            const auto [end, error] = std::from_chars(count.data(), count.data() + count.size(), options.frameLimit);
            if (error != std::errc{} || end != count.data() + count.size() || options.frameLimit == 0)
                throw std::runtime_error("--frames expects a positive integer");
        } else if (flags && (arg == "--addon" || arg == "--addon-at" || arg == "--addon-place")) {
            SceneLayer layer;
            if (arg != "--addon")
                layer.offset = {parseFloat(take(), arg), parseFloat(take(), arg), parseFloat(take(), arg)};
            if (arg == "--addon-place") {
                layer.yawDegrees = parseFloat(take(), arg);
                layer.scale = parseFloat(take(), arg);
                layer.groundAnchor = true;
                if (layer.scale <= 0) throw std::runtime_error("--addon-place expects a positive scale");
            }
            layer.path = take();
            if (layer.path.empty()) throw std::runtime_error("Add-on path must not be empty");
            options.addons.push_back(std::move(layer));
        } else if (flags && arg == "--cutout") {
            if (options.addons.empty()) throw std::runtime_error("--cutout must follow an add-on option");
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
    const auto start = std::chrono::steady_clock::now();
    auto scene = loadComposition(options.path, options.addons, options.maxSize, options.cache);
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    if (options.cache.cook) {
        std::cout << "Prepared " << scene.textures.size()-1 << " KTX2 texture slots in " << options.cache.directory
                  << " (" << elapsed << " s)\n";
        return;
    }
    const auto cached = std::ranges::count_if(scene.textures,[](const Texture& t) { return t.cacheKey != 0; });
    std::cout << "CPU scene load " << elapsed << " s, KTX2 " << cached << '/' << scene.textures.size()-1 << '\n';
    RenderSettings settings;
    const Bounds bounds = scene.bounds;
    Panel panel;
    panel.open = !options.benchmark && options.capture.empty();
    settings.preset = options.preset;
    settings.light = presets[options.preset];
    settings.visible.resize(scene.layerNames.size(), 1);
    if (options.sponzaLamps) settings.lamps = bindSponzaLamps(scene);
    if (!options.camera.empty()) {
        const auto it = std::ranges::find(scene.cameras, options.camera, &SceneCamera::name);
        if (it == scene.cameras.end()) {
            std::string available;
            for (const auto& camera : scene.cameras) available += ' ' + camera.name;
            throw std::runtime_error("No perspective camera named " + std::string(options.camera) +
                                     (available.empty() ? " (none in base scene)" : "; available:" + available));
        }
        panel.camera = int(it - scene.cameras.begin());
    }
    std::cout << "Loaded " << options.path;
    if (!options.addons.empty()) std::cout << " with " << options.addons.size() << " add-on instances";
    std::cout << ": " << scene.draws.size() << " draws, " << scene.primitives.size()
              << " unique primitives, " << scene.textures.size() - 1 << " textures\n";

    const Sdl sdl;
    const auto title = "glTF Viewer - " + options.path.filename().string();
    const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow(title.c_str(), options.width, options.height,
                         SDL_WINDOW_VULKAN | (options.benchmark ? 0 : SDL_WINDOW_RESIZABLE) | SDL_WINDOW_HIGH_PIXEL_DENSITY),
        SDL_DestroyWindow);
    if (!window) throw std::runtime_error(std::string("Create SDL window: ") + SDL_GetError());
    const SDL_WindowID id = SDL_GetWindowID(window.get());
    const auto layers = std::move(scene.layerNames);
    const auto cameras = std::move(scene.cameras);
    Renderer renderer(window.get(), std::move(scene));
    Camera camera;
    camera.speed = options.speed;
    bool reframe = true;
    uint64_t frames{};
    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    std::vector<double> times, gpuTimes;
    auto previous = last;
    for (;;) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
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
                if (!options.benchmark && event.button.windowID == id && event.button.button == SDL_BUTTON_LEFT &&
                    !ImGui::GetIO().WantCaptureMouse)
                    captureMouse(window.get(), true);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (event.motion.windowID == id && SDL_GetWindowRelativeMouseMode(window.get()))
                    camera.look(event.motion.xrel, event.motion.yrel);
                break;
            case SDL_EVENT_KEY_DOWN:
                if (!options.benchmark && event.key.windowID == id && !event.key.repeat) {
                    if (event.key.scancode == SDL_SCANCODE_ESCAPE) captureMouse(window.get(), false);
                    if (event.key.scancode == SDL_SCANCODE_F1) {
                        panel.open = !panel.open;
                        if (panel.open) captureMouse(window.get(), false);
                    }
                    if (event.key.scancode == SDL_SCANCODE_F3) panel.performance = !panel.performance;
                    if (event.key.scancode == SDL_SCANCODE_R && !ImGui::GetIO().WantCaptureKeyboard) reframe = true;
                }
                break;
            default: break;
            }
        }
        const auto now = Clock::now();
        const float seconds = std::min(.05f, std::chrono::duration<float>(now-last).count());
        last = now;
        if (!renderer.prepare()) { SDL_Delay(16); continue; }
        panel.render(settings, renderer.stats(), layers, cameras, reframe);
        if (reframe) {
            if (panel.camera >= 0) camera.startAt(bounds, cameras[panel.camera]);
            else camera.frame(bounds, renderer.aspect());
            reframe = false;
        }
        if (SDL_GetWindowRelativeMouseMode(window.get()) && !ImGui::GetIO().WantCaptureKeyboard) {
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
        if (!renderer.draw(view, settings, capture)) continue;
        ++frames;
        if (options.benchmark) {
            const auto presented = Clock::now();
            if (frames > 15 && !finalFrame)
                times.push_back(std::chrono::duration<double, std::milli>(presented - previous).count());
            // The query read by draw() belongs to the preceding frame.
            if (frames > 16 && renderer.stats().gpuMs > 0) gpuTimes.push_back(renderer.stats().gpuMs);
            previous = presented;
            if (finalFrame && !times.empty()) {
                std::ranges::sort(times);
                std::cout << "Benchmark: " << times.size() << " frames, median " << times[times.size()/2]
                          << " ms, p99 " << times[times.size()*99/100] << " ms";
                if (!gpuTimes.empty()) {
                    std::ranges::sort(gpuTimes);
                    std::cout << "; GPU median " << gpuTimes[gpuTimes.size()/2] << " ms, p99 "
                              << gpuTimes[gpuTimes.size()*99/100] << " ms";
                }
                std::cout << "; " << renderer.stats().draws << " draws, " << renderer.stats().triangles << " triangles, "
                          << renderer.stats().activeLights << " lights, " << renderer.stats().overflow << " overflow\n";
            }
        }
        if (finalFrame) return;
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        auto options = parseArgs(argc, argv);
        if (options.help) { std::cout << usage; return 0; }
        try { run(options); }
        catch (const Renderer::NoBlockCompression&) {
            std::cerr << "BC textures unavailable; reloading original images.\n";
            options.cache = {};
            run(options);
        }
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
}
