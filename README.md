# StrataEngine

Real-time procedural terrain rendering engine built with C++17, an RHI supporting **native Apple Metal** and **Vulkan** (via `glslc` + `spirv-cross`), **Hardware Ray Tracing**, **TAA & 2x Optical-Flow Frame Generation**, **16-layer Toksvig-mipped PBR textures with POM**, **Native C-ABI Plugins & JSON Content Packs**, physical atmosphere LUTs, 4-cascade CSM shadows, volumetric clouds & god-rays, spectral clipmap water with hybrid RT/SSR reflections, dynamic weather, and toroidal zero-stall chunk streaming.

<video
  src="https://github.com/user-attachments/assets/5cdfa1aa-619e-4c56-b038-13edf11fd92b"
  width="100%"
  controls></video>

---

## Features

- **Dual-Backend RHI (`Metal` & `Vulkan`)**:
  - Unified command list, buffer, texture, sampler, indirect draw/dispatch, MRT, acceleration structure, and GPU pass profiler interface.
  - Native **Apple Metal** backend with runtime MSL 3.0 compilation, typed SPIRV-Cross reflection binding maps, and `CAMetalLayer` triple-buffered dual-present pacing.
  - **Vulkan** backend with dynamic descriptor pools, `VK_KHR_ray_query` support (when hardware-capable), and `vkCmd` multi-pass rendering.
- **Hardware Ray Tracing (`--enable-rt`)**:
  - Metal `MTLAccelerationStructure` and Vulkan `VK_KHR_ray_query` inline ray tracing over terrain and foliage BLAS/TLAS instances.
  - Temporally denoised (`rt_denoise.comp`) soft sun shadows (`rt_shadows.comp`), hybrid RT water reflections (`rt_water_refl.comp`) with SSR fallback, and 1-bounce terrain diffuse GI (`rt_gi.comp`).
  - Automatic graceful fallback to CSM + GTAO + SSR on GPUs without hardware ray tracing.
- **Temporal Core & 2x Optical-Flow Frame Generation (`--enable-fg`)**:
  - 3-target MRT (`RGBA16F` HDR + `RG16F` screen-space motion vectors + `R8_UNORM` reactive mask) with 16-sample Halton(2,3) camera jitter and YCoCg variance-clamped Catmull-Rom TAA (`taa.comp`).
  - Decoupled scene tone mapping (`m_sceneLDR`) + hierarchical luma-pyramid optical flow (`fg_luma_pyramid.comp`, `fg_optical_flow.comp`) and disocclusion-aware midpoint synthesis (`fg_interpolate.comp`).
  - Real 2x swapchain pacing (`beginAuxiliaryPresent` / `endAuxiliaryPresent`) presenting interpolated + true frames with crisp, unwarped ImGui overlays and optional MetalFX capability detection.
- **Zero-Stall Compute Terrain & CDLOD Streaming**:
  - In-frame GPU compute chunk generation (`terrain.comp`) with toroidal chunk ring allocation, distance-sorted streaming budgets, frustum culling, and continuous CDLOD vertex morphing (`LOD 0..3`).
- **9 Procedural Biomes (`1`–`9`)**:
  - **Mountains (`1`)**: Alpine granite peaks, snow-capped ridges, and river valleys.
  - **Rolling Hills (`2`)**: Pastoral emerald slopes, meadows, and carved streams.
  - **Deep Canyons (`3`)**: Terraced red sandstone gorges, plateaus, and buttes.
  - **Tropical Islands (`4`)**: Volcanic coastal peaks, sandy beaches, and palm groves.
  - **Multi-Biome World (`5`)**: Continuous continental, moisture, and temperature blending across biomes.
  - **Alpine Emerald Valley (`6`)**: Glacial U-shaped emerald valleys flanked by steep spires and snow summits.
  - **Arctic Tundra & Fjords (`7`)**: Glacial fjord channels, permafrost/lichen lowlands, and frost-dusted pines.
  - **Autumn Highlands (`8`)**: Misty highland lochs, heather/leaf-litter floors, and autumn gold/crimson foliage.
  - **Karst Peaks & Bamboo (`9`)**: Vertical limestone karst towers, winding river plains, and tall bamboo clusters.
- **HDR Lighting, Atmosphere, Shadows & Post-Processing**:
  - Hillaire 2020 transmittance, multi-scattering, and sky-view atmosphere LUTs (`24h` smooth day/night transition, stars, sun/moon).
  - 3D Perlin-Worley volumetric cloud raymarching, dynamic weather presets (Clear, Partly Cloudy, Overcast, Rain, Thunderstorm, Snow, Foggy), lightning flashes, and instanced rain/snow particles.
  - `4096×4096` 4-cascade texel-snapped CSM shadow atlas, half-resolution GTAO + bilateral blur, and quarter-resolution volumetric god-rays.
  - 16-layer `1024×1024` Toksvig-mipped PBR material arrays (`material_bake.comp`, `material_mipgen.comp`), hex-lattice stochastic UV tiling, height-lerp blending, distance-faded Parallax Occlusion Mapping (POM), and disk texture loading (`TGA`/`PPM`/`PGM`/`R16`/`DDS` + macOS ImageIO `PNG`/`JPG`).
  - 5-level Call-of-Duty Karis HDR bloom, AgX / ACES / Reinhard tone mapping, and Contrast-Adaptive Sharpening (CAS).
- **Plugin & Content-Pack SDK (`--plugin-dir`)**:
  - Cross-platform C-ABI native plugin loader (`include/plugin/StrataPluginAPI.h`, `.dylib`/`.so`/`.dll`) supporting render-graph callbacks, ImGui panels, and custom upscaler/frame-gen vtables (includes `strata_sample_plugin`).
  - JSON content pack discovery & hot-reloading (`plugins/example_alpine_pack/pack.json`) for biome presets and custom PBR texture sets.
- **Physical Clipmap Water**:
  - `192×192` concentric radial clipmap mesh driven by compute JONSWAP wave spectra (`water_spectrum.comp`) and interactive ripple ping-pong (`water_ripples.comp`).
  - Depth-buffer Beer-Lambert refraction, seabed caustics, screen-space raymarched reflections (SSR), Fresnel specular glint, shoreline foam, and underwater distortion/absorption.
- **Biome-Dynamic Cached Instanced Foliage (12 Models)**:
  - Layered pines, multi-lobe oaks, palms, saguaro cacti, granite/sandstone boulders, meadow grass, bamboo clusters, mangrove/swamp willows, tropical ferns, cattail reeds, and arctic tundra shrubs.
  - Adapts species, density, shoreline/wetland zoning, and orchard row alignment dynamically per biome and nearby structures.
- **10-Category Procedural Structure Generator (`StructureRenderer`)**:
  - 18 procedural PBR meshes with CSM shadows, Hardware RT BLAS/TLAS integration, and OBB + walkable deck collision across all 10 categories: Forests & Shrines, Water Bodies (Docks & Waterfalls), Mountains (Watchtowers), Caves & Mine Tunnels, Human Settlements (Villages & Town Halls), Infrastructure (Roads, Bridges, Railways, Power-Line Pylons), Agriculture (Barns, Silos, Windmills, Rice Paddies), Rock & Desert Arches/Hoodoos, Wetlands (Stilt Shacks), and Ruins (Stepped Temples & Colonnades).
- **Walkable Player Mode (`[Y]` / `--player-mode`)**:
  - Switch seamlessly between Free-Fly and grounded Human Walk Mode (`1.75 m` standing eye height, `1.05 m` crouch, walking/sprinting, jumping with coyote time, swimming/diving in water, head-bob, and collision across terrain slopes, bridges, docks, caves, buildings, and tree trunks).

---

## Controls & CLI

### CLI Options
```bash
./build/strata                                    # Interactive launch (Metal default on macOS, Vulkan elsewhere)
./build/strata --backend metal                    # Force Apple Metal backend
./build/strata --backend vulkan                   # Force Vulkan backend
./build/strata --enable-rt                        # Enable Hardware Ray Tracing (with software fallback)
./build/strata --enable-fg                        # Enable 2x Optical-Flow Frame Generation
./build/strata --player-mode                      # Start directly in walkable Player Mode
./build/strata --material-res 2048                # Use 2048x2048 16-layer PBR material arrays
./build/strata --plugin-dir <path>                # Scan an additional directory for native plugins & content packs
./build/strata --smoke-test                       # Render 5 frames cleanly and print GPU/CPU/pass timings
```

### Keyboard & Mouse
| Key | Description |
| :--- | :--- |
| **W, A, S, D** | Move camera (Fly in FreeFly, Walk/Swim on ground in Player Mode) |
| **Shift / Ctrl** | Turbo (FreeFly) or Sprint / Crouch & Dive (Player Mode) |
| **Space / Q** | Fly up/down (FreeFly) or Jump / Swim up (Player Mode) |
| **Y** | Toggle between Free-Fly Camera and Walkable Player Mode |
| **Tab / Esc** | Toggle mouse capture (unlock cursor for ImGui panel) / Exit |
| **1 - 9** | Switch biome presets (Mountains, Hills, Canyons, Islands, Multi-Biome, Alpine Valley, Arctic Tundra, Autumn Highlands, Karst Peaks) |
| **R** | Randomize world seed |
| **T / [ / ]** | Pause/resume or scrub time of day (`30 min` steps) |
| **G / B / N / O / P** | Toggle water, adjust wave amplitude, raise/lower water level |
| **E / U / I** | Toggle foliage and adjust foliage density |
| **Z / X / C / V** | Adjust terrain amplitude and noise frequency |
| **- / =** | Adjust chunk view radius |
| **L / J / K** | Toggle auto/manual LOD and step LOD level |
| **M / F / H** | Cycle debug modes, toggle wireframe, toggle HUD/ImGui panel |

---

## Project Structure

```
StrataEngine/
├── CMakeLists.txt
├── scripts/
│   └── gen_metal_map.py
├── plugins/
│   ├── sample_plugin/
│   └── example_alpine_pack/
├── include/
│   ├── app/Application.hpp
│   ├── camera/Camera.hpp
│   ├── core/
│   ├── plugin/
│   ├── renderer/
│   ├── rhi/
│   └── terrain/
├── shaders/
│   ├── atmo_*.comp, cloud_noise_bake.comp, bloom_*.comp
│   ├── gtao*.comp, material_*.comp, volumetric_rays.comp
│   ├── rt_*.comp, terrain_rt_verts.comp
│   ├── taa.comp, fg_*.comp, present_blit.{vert,frag}
│   ├── terrain.{comp,vert,frag}, shadow_terrain.vert
│   ├── foliage.{vert,frag}, shadow_foliage.vert
│   ├── structure.{vert,frag}, shadow_structure.vert
│   ├── sky.{vert,frag}, precipitation.{vert,frag}, postprocess.{vert,frag}
│   └── water*.{comp,vert,frag}
└── src/
    ├── app/
    ├── camera/
    ├── core/
    ├── plugin/
    ├── main.cpp
    ├── renderer/
    ├── rhi/{RHIFactory.cpp, metal/, vulkan/}
    └── terrain/
```

---

## Building & Running

### Prerequisites
1. **C++17 Compiler** (Clang 12+, GCC 10+, or MSVC 2019+) & Objective-C++ on macOS
2. **CMake 3.22+** & **Python 3** (for SPIRV-Cross reflection binding maps on macOS)
3. **Vulkan SDK / `glslc`** (and `spirv-cross` on macOS for Metal MSL cross-compilation)
4. **GLFW3**, **GLM**, and Dear ImGui in `vendor/imgui`

### macOS (Apple Silicon & Intel)
```bash
brew install cmake ninja glfw glm shaderc spirv-cross
# Or install LunarG Vulkan SDK (includes glslc, spirv-cross, and MoltenVK)

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
./build/strata --backend metal
```

### Linux (Ubuntu / Debian / Arch)
```bash
# Ubuntu / Debian:
sudo apt update && sudo apt install build-essential cmake ninja-build libvulkan-dev libglfw3-dev libglm-dev glslc

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/strata --backend vulkan
```

### Windows (MSVC + Vulkan SDK + vcpkg)
```cmd
vcpkg install glfw3:x64-windows glm:x64-windows
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=[path-to-vcpkg]/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
.\build\Release\strata.exe
```
