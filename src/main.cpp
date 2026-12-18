#include "camera.hpp"
#include "renderer.hpp"
#include "scene.hpp"
#include "ui.hpp"
#include "surface.hpp"
#include "probes.hpp"
#include <fstream>
#include <iomanip>
#include <sstream>
#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <SDL3/SDL.h>

#include <charconv>
#include <chrono>
#include <ctime>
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
    "  --environment ID NAME  Tag the base or preceding add-on as static environment.\n"
    "  --model ID NAME        Group preceding add-on with all copies of a test model.\n"
    "  --list-models          List group IDs, instance counts and draw counts, then exit.\n"
    "  --gaussian TARGET      Group ID, tests, environment or all (repeatable).\n"
    "  --hide TARGET          Hide a group or section (repeatable).\n"
    "  --focus ID / --solo ID Frame representative / also isolate group in its section.\n"
    "  --lod auto|high|medium|low  Gaussian density. --splat-scale 0.35..2\n"
    "  --cook-splats DIR / --splat-cache DIR   Write / read surface cache.\n"
    "  --bake-gi DIR / --gi-cache DIR          Write / read all preset probes.\n"
    "  --probes --reflections --ssgi           Independent GI options (off by default).\n"
    "  --sweep DIR            Isolated Gaussian coverage check per model type.\n"
    "  --benchmark            Run a repeatable camera sweep (default: 180 frames).\n"
    "  --metrics FILE.csv     Benchmark per-frame timings and memory, no capture.\n"
    "  --sequence DIR         Replay camera path and save numbered BMPs without timing.\n"
    "  --capture FILE.bmp     Save the last frame (default: one frame).\n"
    "Click to capture the mouse; Escape to release. Move with WASD,\n"
    "E/Q to rise/descend, Shift to boost, R to reset the view.\n";

struct Options {
    std::filesystem::path path;
    AssetCache cache;
    std::vector<SceneLayer> addons;
    ModelTag base{"scene","Scene"};
    std::string_view camera;
    float speed{};
    uint64_t frameLimit{};
    bool benchmark{}, sponzaLamps{}, help{};
    uint32_t maxSize{2048};
    int preset{}, width{1280}, height{720};
    std::string capture, focus, metrics;
    std::filesystem::path surfaceCache, giCache, sequence, sweep;
    std::vector<std::string> gaussian, hidden;
    bool solo{}, list{}, cookSplats{}, bake{}, probes{}, reflections{}, ssgi{};
    int lod{};
    float splatScale{1};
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
        else if (flags && arg=="--list-models") options.list=true;
        else if (flags && (arg=="--model" || arg=="--environment")) {
            if (options.addons.empty() && (arg=="--model" || options.path.empty()))
                throw std::runtime_error("Group tags must follow a scene; --model requires an add-on");
            auto& tag=options.addons.empty()?options.base:options.addons.back().tag;
            tag={std::string(take()),std::string(take()),arg=="--environment"};
            if (tag.id.empty()) throw std::runtime_error("Missing group ID");
        }
        else if (flags && arg=="--gaussian") options.gaussian.emplace_back(take());
        else if (flags && arg=="--hide") options.hidden.emplace_back(take());
        else if (flags && (arg=="--focus" || arg=="--solo")) { options.focus=take(); options.solo=arg=="--solo"; }
        else if (flags && arg=="--probes") options.probes=true;
        else if (flags && arg=="--reflections") options.reflections=true;
        else if (flags && arg=="--ssgi") options.ssgi=true;
        else if (flags && arg=="--metrics") { options.metrics=take(); options.benchmark=true; }
        else if (flags && arg=="--sequence") options.sequence=take();
        else if (flags && arg=="--sweep") options.sweep=take();
        else if (flags && (arg=="--cook-splats" || arg=="--splat-cache")) {
            options.surfaceCache=take(); options.cookSplats=arg=="--cook-splats";
        } else if (flags && (arg=="--bake-gi" || arg=="--gi-cache")) {
            options.giCache=take(); options.bake=arg=="--bake-gi";
        } else if (flags && arg=="--lod") {
            const auto mode=take();
            constexpr std::string_view names[]{"auto","high","medium","low"};
            auto it=std::ranges::find(names,mode);
            if (it==std::end(names)) throw std::runtime_error("Expected auto, high, medium or low");
            options.lod=int(it-names);
        } else if (flags && arg=="--splat-scale") {
            options.splatScale=parseFloat(take(),arg);
            if (options.splatScale<.35f || options.splatScale>2) throw std::runtime_error("Splat scale must be 0.35..2");
        }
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
    if (!options.sweep.empty() && (options.benchmark || !options.capture.empty() || !options.sequence.empty() || options.frameLimit))
        throw std::runtime_error("--sweep controls its own frames and captures");
    if (!options.sequence.empty() && (options.benchmark || !options.capture.empty()))
        throw std::runtime_error("Run --sequence separately from --benchmark, --metrics and --capture");
    if (!options.frameLimit) options.frameLimit = options.benchmark || !options.sequence.empty() ? 180 : (!options.capture.empty() ? 1 : 0);
    if (!options.metrics.empty() && (!options.capture.empty() || options.frameLimit<17))
        throw std::runtime_error("--metrics needs at least 17 frames and no capture");
    if (int(options.cache.cook)+options.cookSplats+options.bake+options.list>1) throw std::runtime_error("Select one preprocessing operation");
    if (options.bake) {
        options.cache={};
        // Avoid decoding or uploading the test assets for an environment-only bake.
        std::erase_if(options.addons,[](const SceneLayer& layer){return !layer.tag.environment;});
    }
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
    const bool sweep=!options.sweep.empty();
    const bool replay=options.benchmark || !options.sequence.empty();
    const bool automatic=replay || sweep;
    panel.open = !automatic && options.capture.empty();
    settings.preset = options.preset;
    settings.light = presets[options.preset];
    if (options.sponzaLamps) settings.lamps = bindSponzaLamps(scene);
    settings.models=registerModels(scene,options.addons,options.base);
    auto& models=settings.models;
    settings.surfaceCache=options.surfaceCache;
    settings.giCache=options.giCache;
    settings.probes=options.probes; settings.reflections=options.reflections; settings.ssgi=options.ssgi;
    settings.lod=options.lod; settings.splatScale=options.splatScale;
    if (options.list) {
        for (const auto& g:models.groups)
            std::cout<<(g.tag.environment?"Environment":"Model")<<'\t'<<g.tag.id<<'\t'<<g.count<<'\t'<<g.draws<<'\t'<<g.tag.label<<'\n';
        return;
    }
    if (options.cookSplats) {
        size_t count=0;
        const auto begin=std::chrono::steady_clock::now();
        for (const auto& p:scene.primitives) count+=surface({scene.vertices,scene.indices,p},settings.surfaceCache,true).samples.size();
        std::cout<<"Prepared "<<count<<" splats (all LODs), "<<count*sizeof(Splat)/1048576.<<" MiB payload, "
                 <<std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count()<<" s\n";
        return;
    }
    if (options.bake) {
        auto field=std::make_unique<ProbeField>();
        if (!probeCache(*field,scene,settings,true)) throw std::runtime_error("Missing bake directory");
        std::cout<<"Baked three preset probe fields, "<<sizeof(ProbeField)/1048576.<<" MiB payload, "
                 <<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()-elapsed<<" s\n";
        return;
    }
    auto find=[&](const std::string& id){
        auto it=std::ranges::find_if(models.groups,[&](const auto& g){ return g.tag.id==id; });
        if (it==models.groups.end()) throw std::runtime_error("Unknown model group "+id+" (see --list-models)");
        return int(it-models.groups.begin());
    };
    auto set=[&](const std::string& id,bool ModelGroup::*field,bool value){
        if (id=="all" || id=="tests" || id=="environment") {
            for (auto& g:models.groups) if (id=="all" || g.tag.environment==(id=="environment")) g.*field=value;
        } else models.groups[find(id)].*field=value;
    };
    for (const auto& id:options.gaussian) set(id,&ModelGroup::gaussian,true);
    if (!options.focus.empty()) {
        panel.focus=find(options.focus);
        if (!models.groups[panel.focus].draws) throw std::runtime_error("Cannot focus a light-only group");
        if (options.solo) models.solo(panel.focus);
    }
    for (const auto& id:options.hidden) set(id,&ModelGroup::shown,false);
    const auto targets=models.sweepTargets();
    if (sweep) {
        if (targets.empty()) throw std::runtime_error("No model groups to check");
        set("all",&ModelGroup::shown,false);
        std::filesystem::create_directories(options.sweep);
        settings.debug=11;
        settings.ssgi=settings.shadows=settings.probes=settings.reflections=false;
    }
    if (!options.sequence.empty()) std::filesystem::create_directories(options.sequence);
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
                         SDL_WINDOW_VULKAN | (automatic ? 0 : SDL_WINDOW_RESIZABLE) | SDL_WINDOW_HIGH_PIXEL_DENSITY),
        SDL_DestroyWindow);
    if (!window) throw std::runtime_error(std::string("Create SDL window: ") + SDL_GetError());
    const SDL_WindowID id = SDL_GetWindowID(window.get());
    const auto cameras = std::move(scene.cameras);
    Renderer renderer(window.get(),std::move(scene),settings);
    std::ofstream csv;
    csv.exceptions(std::ios::badbit|std::ios::failbit);
    if (sweep) {
        csv.open(options.sweep/"coverage.csv");
        csv<<"id,instances,status,pixels,splats,submitted_draws,expected_draws,attempts\n";
    } else if (!options.metrics.empty()) {
        csv.open(options.metrics);
        csv<<"frame,frame_ms,cpu_ms,gpu_ms,shadow_ms,gaussian_ms,polygon_blend_ms,resolve_gi_ms,post_ms,draws,triangles,splats,mesh_mib,maps_mib,splats_mib,targets_mib,allocated_mib,convert_ms,upload_ms,cache_hits,probe_valid,scene_load_ms\n";
    }
    size_t groupIndex=0, failures=0, placements=0;
    int attempt=0;
    Stats pending;
    double frameMs=0,cpuMs=0;
    Camera camera;
    camera.speed = options.speed;
    bool reframe = true;
    uint64_t frames{};
    using Clock = std::chrono::steady_clock;
    auto last = Clock::now();
    std::vector<double> times, gpuTimes;
    auto previous = last;
    auto previousCPU=std::clock();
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
                if (!automatic && event.button.windowID == id && event.button.button == SDL_BUTTON_LEFT &&
                    !ImGui::GetIO().WantCaptureMouse)
                    captureMouse(window.get(), true);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (event.motion.windowID == id && SDL_GetWindowRelativeMouseMode(window.get()))
                    camera.look(event.motion.xrel, event.motion.yrel);
                break;
            case SDL_EVENT_KEY_DOWN:
                if (!automatic && event.key.windowID == id && !event.key.repeat) {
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
        panel.render(settings,renderer.stats(),cameras,reframe);
        if (reframe) {
            if (panel.focus>=0) camera.frame(models.groups[panel.focus].representative,renderer.aspect());
            else if (panel.camera >= 0) camera.startAt(bounds, cameras[panel.camera]);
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
        const float phase=replay && options.frameLimit>1 ? 6.2831853f*float(frames)/float(options.frameLimit-1) : 0.f;
        if (sweep || (replay && panel.focus>=0)) {
            const size_t target=sweep?targets[groupIndex]:size_t(panel.focus);
            auto& group=models.groups[target];
            if (sweep) { models.solo(target); group.gaussian=true; }
            const auto& box=sweep?group.bounds:group.representative;
            view.frame(box,renderer.aspect());
            const float a=sweep?attempt*1.5707963f:phase;
            const auto direction=normalized({std::sin(a+.5f),sweep && attempt%2?-.45f:.32f,std::cos(a+.5f)});
            float distance=length(view.position-box.center())*(sweep?1.f:1.45f-.6f*std::cos(phase));
            view.position=box.center()+direction*distance;
            view.aim(direction*-1);
        } else if (replay) {
            view.yaw += 0.28f * std::sin(phase);
            view.position = view.position + camera.forward() * (0.25f * (1.0f - std::cos(phase)));
        }
        const bool finalFrame=frames+1==options.frameLimit;
        std::string path=finalFrame?options.capture:"";
        if (sweep) path=(options.sweep/(models.groups[targets[groupIndex]].tag.id+".bmp")).string();
        if (!options.sequence.empty()) {
            std::ostringstream name;
            name<<std::setfill('0')<<std::setw(6)<<frames<<".bmp";
            path=(options.sequence/name.str()).string();
        }
        if (!renderer.draw(view,settings,path.empty()?nullptr:path.c_str())) continue;
        if (sweep) {
            const auto& stats=renderer.stats();
            const auto& group=models.groups[targets[groupIndex]];
            const bool complete=stats.splatDraws==group.draws && !stats.triangles;
            const bool ok=stats.coverage && stats.splats && complete;
            if (++attempt<4 && !ok && stats.splats) continue;
            csv<<group.tag.id<<','<<group.count<<','<<(ok?"ok":!complete?"missing_draws":"no_pixels")<<','
               <<stats.coverage<<','<<stats.splats<<','<<stats.splatDraws<<','<<group.draws<<','<<attempt<<std::endl;
            failures+=!ok;
            placements+=group.count;
            attempt=0;
            if (++groupIndex==targets.size()) {
                std::cout<<groupIndex-failures<<'/'<<groupIndex<<" groups have Gaussian coverage ("<<placements<<" placements)\n";
                if (failures) throw std::runtime_error("Incomplete sweep; see coverage.csv");
                return;
            }
            continue;
        }
        ++frames;
        if (options.benchmark) {
            const auto presented = Clock::now();
            const auto& current=renderer.stats();
            if (frames>16 && csv.is_open()) {
                csv<<frames-1<<','<<frameMs<<','<<cpuMs<<','<<current.gpuMs;
                for (auto value:current.passes) csv<<','<<value;
                csv<<','<<pending.draws<<','<<pending.triangles<<','<<pending.splats<<','<<pending.geometryMiB<<','<<pending.textureMiB
                   <<','<<pending.splatMiB<<','<<pending.targetMiB<<','<<pending.allocationMiB<<','<<pending.conversionMs<<','<<pending.uploadMs
                   <<','<<pending.cacheHits<<','<<pending.giValid<<','<<elapsed*1000<<'\n';
            }
            pending=current;
            frameMs=std::chrono::duration<double,std::milli>(presented-previous).count();
            const auto cpu=std::clock();
            cpuMs=1000.*double(cpu-previousCPU)/CLOCKS_PER_SEC;
            previousCPU=cpu;
            if (frames > 15 && !finalFrame) times.push_back(frameMs);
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
