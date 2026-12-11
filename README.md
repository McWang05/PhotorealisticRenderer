# Photorealistic Automotive Renderer

An interactive OpenGL 4.5 PBR automotive showroom renderer written in C++17. It renders a Porsche 911 GT3 RS inside a 3D showroom environment with dual-layer clear-coat PBR materials, procedural studio Image-Based Lighting (IBL), planar mirror reflections, refractive glass, and a shadow-catcher ground plane.

## Features

- **Dual-Layer Automotive PBR Shader**: Cook-Torrance GGX specular + diffuse base layer paired with an outer clear-coat layer using smooth geometric normals (`N_geo`) and perturbed micro-detail normals, ACES Filmic tone mapping, and gamma correction.
- **Procedural Studio IBL**:
  - `512x512` HDR procedural studio softbox cubemap
  - `32x32` convolved diffuse irradiance cubemap
  - `256x256` importance-sampled prefiltered specular cubemap (5 roughness mip levels)
  - `512x512` BRDF integration LUT
  - Configurable `iblExposure` scaling (`0.50` default)
- **6-Light Showroom Rig**: 4 overhead ceiling lights and 2 front/rear fill lights illuminating both the vehicle and showroom.
- **Planar Mirror Reflections**: Dedicated per-mirror FBO render passes (`1280x720`) with oblique clip planes (`GL_CLIP_DISTANCE0`) for left, right, and center rearview mirrors.
- **Shadow-Catcher Ground Plane**: `2048x2048` depth shadow map with 5x5 PCF soft shadows and car-aligned undercarriage contact ambient occlusion.
- **Transparent Glass Pass**: Fresnel-blended reflection and Snell refraction (`IOR 1.52`) plus direct specular highlights.
- **Interactive Paint Presets & Detail Maps**: Switch between 5 paint finishes on the fly and toggle normal/roughness detail maps (`M`, off by default).
- **Material Classification & Texture Filtering**: Automatically classifies car and showroom materials (glossy carbon fiber weave, satin metallic rims, chrome accents, yellow-gold brake calipers, non-cutout rubber tires, and alpha-cutout decals/grills/stitching) while ignoring dummy flat normals and baked AO atlases as roughness maps.

## Project Structure

```text
PhotorealisticRenderer/
├── CMakeLists.txt          # CMake build configuration (fetches GLFW, GLM, Assimp)
├── include/
│   ├── glad/               # OpenGL 4.5 loader headers
│   ├── KHR/
│   └── stb_image.h         # Texture loading
├── src/
│   ├── glad.c              # GLAD implementation
│   └── main.cpp            # Renderer, shaders, model/material loader, camera & input
└── assets/
    ├── models/             # Car models (default: nohesi_porsche_gt3rs_vlct/template.obj)
    └── Showroom/           # 3D showroom environment (showroom.fbx)
```

> **Note:** Asset paths are resolved relative to the current working directory and executable location (searching up parent folders for `assets/`), so you can run the binary from the repo root or `build/` folder without hardcoded drive paths.

## Building & Running

### Prerequisites

- **CMake** 3.15 or newer
- **C++17** compiler (tested with MSVC / Visual Studio on Windows)
- **OpenGL 4.5** capable GPU and drivers
- Internet access on first CMake configure (to fetch `glfw 3.3.8`, `glm`, and `assimp v5.2.5` via `FetchContent`)

### Build Steps (Windows / PowerShell)

```powershell
cmake -B build
cmake --build build --config Debug
.\build\Debug\PhotorealisticCarRenderer.exe
```

For an optimized release build:

```powershell
cmake --build build --config Release
.\build\Release\PhotorealisticCarRenderer.exe
```

## Controls

### Camera & Interior Inspection

| Input | Orbit Mode (Default) | Interior / Free-Look Mode |
| --- | --- | --- |
| **Left-Click + Drag** | Orbit around target (`-60°` to `85°` pitch) | Look around in place (`-85°` to `85°` pitch) |
| **Right / Middle-Click + Drag** | Pan orbit target | Pan camera position |
| **Scroll Wheel** | Zoom in/out (`0.15 m` – `20.0 m`) | Step forward / backward along view direction |
| **`W` / `S`** | Move orbit target forward / backward | Fly forward / backward |
| **`A` / `D`** | Strafe orbit target left / right | Strafe left / right |
| **`E` / `Q`** | Move orbit target up / down | Move up / down |
| **`Left` / `Right Shift` (Hold)** | Faster target panning (`3.2 m/s`) | Faster flight speed (`3.2 m/s`) |
| **`I`** | Jump directly inside the cabin (auto-pauses car rotation) | Re-center inside the cabin |
| **`C`** | Switch to Free-Look mode from current viewpoint | Return to Orbit mode |
| **`R`** | Reset camera to default exterior view and `carAngle = 0` | Reset to default exterior Orbit view |

### Scene & Material Controls

| Key | Action |
| --- | --- |
| **`Space`** | Toggle turntable auto-rotation |
| **`1`** | Default model paint |
| **`2`** | Guards Red paint preset |
| **`3`** | Shark Blue paint preset |
| **`4`** | GT Silver paint preset |
| **`5`** | Acid Green paint preset |
| **`M`** | Toggle normal & roughness detail maps (off by default) |
| **`Esc`** | Close application |
