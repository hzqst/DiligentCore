# Super Resolution

A unified super resolution upscaling library that abstracts multiple hardware-accelerated and software-based
backends behind two interfaces: `ISuperResolutionFactory` (enumeration, configuration, and creation) and
`ISuperResolution` (per-frame execution). The module automatically discovers available upscaler implementations
at factory creation time based on the render device type.

## Supported Backends

| Variant              | Type     | Graphics API        | Description                                                      |
|----------------------|----------|---------------------|------------------------------------------------------------------|
| NVIDIA DLSS          | Temporal | D3D11, D3D12, Vulkan| Deep-learning based temporal upscaler via NVIDIA NGX SDK         |
| Microsoft DirectSR   | Temporal | D3D12               | Windows built-in temporal upscaler via DirectSR API, disabled by default (see [DirectSR](#directsr)) |
| AMD FSR (FFX)        | Temporal | D3D12, Vulkan       | FSR 4 or FSR 3.1 via the AMD FSR SDK, Windows x64 (see [AMD FSR](#amd-fsr)) |
| AMD FSR              | Spatial  | All                 | Shader-based spatial upscaler (Edge Adaptive Upsampling + Contrast Adaptive Sharpening) |
| Apple MetalFX Spatial| Spatial  | Metal               | Hardware-accelerated spatial upscaler via MetalFX framework      |
| Apple MetalFX Temporal| Temporal| Metal               | Hardware-accelerated temporal upscaler via MetalFX framework     |

### DirectSR

DirectSR is disabled by default. Set the `DILIGENT_NO_DSR` CMake option to `OFF` to enable it.

DirectSR uses a preview version of `D3D12Core.dll`, which requires Developer Mode to be enabled in Windows. Applications
that ship this version can't use Direct3D12 on other systems, and may fail to create a Vulkan swap chain.

## Spatial vs Temporal Upscaling

**Spatial** upscaling operates on a single frame. It requires only the low-resolution color texture as input and
produces an upscaled image using edge-aware filtering and optional sharpening. No motion vectors, depth buffer,
or jitter pattern is needed.

**Temporal** upscaling accumulates information from multiple frames. In addition to the color texture it requires:

- **Depth buffer** — for reprojection and disocclusion detection
- **Motion vectors** — per-pixel 2D motion in pixel space
- **Jitter offset** — sub-pixel offset applied to the projection matrix each frame (typically a Halton sequence)

Optional temporal inputs include:

- **Exposure texture** — a 1x1 texture containing the exposure scale value in the R channel.
  Ignored when `SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE` is set.
- **Reactive mask** — per-pixel value in [0, 1] controlling how much the current frame
  influences the final result. A value of 0.0 uses normal temporal accumulation; values closer
  to 1.0 reduce reliance on history. Useful for alpha-blended objects, particles, or areas
  with inaccurate motion vectors. It is recommended to clamp the maximum reactive value to
  around 0.9, as values very close to 1.0 rarely produce good results.
- **Ignore history mask** — a binary per-pixel mask where non-zero values
  indicate that temporal history should be completely discarded for that pixel (e.g. newly
  revealed areas after disocclusion).

## Jitter

Temporal upscalers rely on sub-pixel jitter applied to the projection matrix each frame to reconstruct detail
above the input resolution. The upscaler provides a recommended jitter pattern (Halton 2,3 sequence by default)
via `ISuperResolution::GetJitterOffset()`. The returned values are in **pixel space** (typically in the (-0.5, 0.5) range)
and must be converted to **clip space** before being added to the projection matrix:

```cpp
float JitterX = 0, JitterY = 0;
pSR->GetJitterOffset(FrameIndex, JitterX, JitterY);

// Convert from pixel space to clip space
float JitterClipX = +JitterX / (0.5f * InputWidth);
float JitterClipY = -JitterY / (0.5f * InputHeight);

// Apply to projection matrix (offset the X and Y translation components)
ProjMatrix[2][0] += JitterClipX;
ProjMatrix[2][1] += JitterClipY;
```

The Y component is negated because the pixel-space Y axis points downward while the clip-space Y axis points upward.
The same `JitterX` / `JitterY` values in pixel space must also be passed to `ExecuteSuperResolutionAttribs`
so the upscaler can undo the jitter during reprojection.

For spatial upscaling, `GetJitterOffset()` returns zero for both components and jitter is not needed.

## Texture MIP Bias

When rendering at a lower resolution for upscaling, the GPU selects coarser mipmap levels because screen-space
derivatives are larger relative to the texture coordinate range. To preserve texture detail that the upscaler
will reconstruct, apply a negative MIP LOD bias to texture samplers:

$$
\text{MipBias} = \log_2\left(\frac{\text{InputWidth}}{\text{OutputWidth}}\right)
$$

The bias should be applied to all material texture samplers (albedo, normal, roughness, etc.) via
`SamplerDesc::MipLODBias`. This compensates for the lower render resolution and prevents the upscaled
image from looking blurry.

## Motion Vectors

The API expects per-pixel 2D motion vectors in **pixel space** using the `Previous − Current` convention.

Use `MotionVectorScaleX` / `MotionVectorScaleY` to convert motion vectors from their native space
and adjust the sign convention at execution time. For example, if the shader computes
`NDC_Current − NDC_Previous`:

```cpp
// Negate direction and convert NDC to pixel space
ExecAttribs.MotionVectorScaleX = -0.5f * static_cast<float>(InputWidth);
ExecAttribs.MotionVectorScaleY = +0.5f * static_cast<float>(InputHeight);
```

X is negative to flip direction; Y is positive because the direction flip and the NDC-to-pixel Y axis flip cancel out.
If motion vectors are already in the `Previous − Current` convention, use `+0.5` for X and `-0.5` for Y.

Motion vectors must use the same resolution as the source color image.

## Optimization Types

`SUPER_RESOLUTION_OPTIMIZATION_TYPE` controls the quality/performance trade-off and determines the recommended
input resolution relative to the output. Default scale factors used when the backend does not provide its own:

| Optimization Type         | Scale Factor | Render Resolution (% of output) |
|---------------------------|:------------:|:-------------------------------:|
| `MAX_QUALITY`             | 0.75         | 75%                             |
| `HIGH_QUALITY`            | 0.69         | 69%                             |
| `BALANCED`                | 0.56         | 56%                             |
| `HIGH_PERFORMANCE`        | 0.50         | 50%                             |
| `MAX_PERFORMANCE`         | 0.34         | 34%                             |
| `NATIVE`                  | 1.00         | 100% (see below)                |

Use `ISuperResolutionFactory::GetSourceSettings()` to query the exact optimal input resolution for a given
backend, output resolution, and optimization type. It returns a `SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS`:

| Status        | Meaning                                                                                              |
|---------------|------------------------------------------------------------------------------------------------------|
| `SUCCESS`     | The variant provides settings for exactly the requested optimization type.                           |
| `UNSUPPORTED` | The attributes are valid, but the variant does not provide the type for this output, format and flags. |
| `ERROR`       | The variant is not found, the attributes are invalid, or the backend query failed.                   |

Unless the status is `SUCCESS`, the settings are zero-initialized; the requested optimization type is never
substituted with another one. On success, `MinInputWidth`/`MinInputHeight` and `MaxInputWidth`/`MaxInputHeight`
report the supported input range. Pass the queried optimization type in `SuperResolutionDesc::OptimizationType`
when creating the upscaler: backends that select a quality mode when they create their feature (DLSS) use it.

`SUPER_RESOLUTION_OPTIMIZATION_TYPE_NATIVE` is temporal anti-aliasing at the output resolution (NVIDIA DLAA):
the input, minimum and maximum resolutions all equal the output resolution. It is appended after the other
types, so it does not follow their decreasing-resolution order. Only variants that report
`SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_NATIVE_RESOLUTION` accept it (currently DLSS and temporal FSR); DirectSR and
spatial FSR return `UNSUPPORTED`. Do not confuse it with `SUPER_RESOLUTION_TEMPORAL_CAP_FLAG_NATIVE`, which only means that the
variant is a native backend rather than a software fallback.

## AMD FSR

There are two independent FSR variants, both with `SUPER_RESOLUTION_PROVIDER_FSR`. Tell them apart by
`SuperResolutionInfo::Type`:

- **Spatial**: the shader-based FSR 1, available on every device.
- **Temporal**: the upscaler of the [AMD FSR SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), obtained
  from the pinned [hzqst/ffx-sdk](https://github.com/hzqst/ffx-sdk) commit. Set `DILIGENT_NO_FFX` to build without it.

The SDK selects the newest FSR version that the device supports, including newer versions provided by the AMD driver.
FSR 4 requires a supported AMD GPU, other devices get FSR 3.1. The variant name reports the version, e.g.
`FFX: FSR 4.1.2` or `FFX: FSR 3.1.6`, so a temporal FSR variant does not imply FSR 4.

The temporal variant maps the optimization types to the FSR quality modes:

| Optimization Type  | FSR Quality Mode         |
|--------------------|--------------------------|
| `MAX_QUALITY`      | `UNSUPPORTED`            |
| `HIGH_QUALITY`     | Quality (1.5x)           |
| `BALANCED`         | Balanced (1.7x)          |
| `HIGH_PERFORMANCE` | Performance (2.0x)       |
| `MAX_PERFORMANCE`  | Ultra Performance (3.0x) |
| `NATIVE`           | NativeAA (1.0x)          |

The color input must be linear HDR. The temporal variant ignores `ExecuteSuperResolutionAttribs::ExposureScale` and the
ignore history mask. Whether it supports the reactive mask depends on the FSR version; check the capability flags.

`Execute()` flushes the context, so the context must be immediate and must not have open debug groups. The texture views
must select the first mip level and array slice.

The runtime consists of `amd_fidelityfx_loader_*.dll` and `amd_fidelityfx_upscaler_*.dll`, where `*` is `dx12` or `vk`.
Call `copy_ffx_upscaler_dlls(target ${DILIGENT_FFX_BACKENDS})` to deploy them next to the executable. Without them, the
temporal variant is not enumerated.

The runtime reuses its descriptors and constant buffers after a fixed number of executions and does not wait for the GPU,
so limit the number of frames in flight, as a swap chain does. The SDK is built for up to 4 queued frames.

On Vulkan, the temporal variant is only enumerated if the `ShaderFloat16` device feature is enabled when creating the
engine, unless the device does not support it. On AMD GPUs, the engine enables the other extensions that FSR 4 uses, if
they are supported. An application that passes `VkPhysicalDeviceVulkan12Features` or `VkPhysicalDeviceVulkan13Features`
in `EngineVkCreateInfo::pDeviceExtensionFeatures` must enable `vulkanMemoryModel`, `subgroupSizeControl` and
`shaderIntegerDotProduct` there itself. The Vulkan validation layers report `VUID-vkCmdDispatch-OpImageWrite-08795` for
the shaders of FSR 4.1.2.

## Usage

### Creating the Factory

On Windows, DLSS SR and Ray Reconstruction share `DiligentNGX_64d.dll` or
`DiligentNGX_64r.dll`. `copy_required_dlls()` deploys this runtime automatically.
Standalone consumers that manage DLL deployment themselves must call
`copy_diligent_ngx_runtime(target)` as well as `copy_dlss_dlls(target)`.
The factory and upscaler retain their NGX runtime references independently, so an
upscaler may outlive its factory and coexist with Ray Reconstruction objects.

The factory is created per render device. On Windows, the module can be loaded as a shared library:

```cpp
#include "SuperResolutionFactoryLoader.h"

RefCntAutoPtr<ISuperResolutionFactory> pSRFactory;
SuperResolutionFactoryCreateInfo FactoryCreateInfo;
FactoryCreateInfo.pDevice = pDevice;
LoadAndCreateSuperResolutionFactory(FactoryCreateInfo, &pSRFactory);
```

`SuperResolutionFSRCreateInfo` can provide archived pipeline states for FSR, avoiding runtime shader compilation:

```cpp
SuperResolutionFSRCreateInfo FSRCreateInfo;
FSRCreateInfo.pDearchiver = pDearchiver;
FSRCreateInfo.EASUPSOName = "FSR::EASU PSO";
FSRCreateInfo.RCASPSOName = "FSR::RCAS PSO";

SuperResolutionFactoryCreateInfo FactoryCI;
FactoryCI.pDevice        = pDevice;
FactoryCI.pFSRCreateInfo = &FSRCreateInfo;

RefCntAutoPtr<ISuperResolutionFactory> pSRFactory;
LoadAndCreateSuperResolutionFactory(FactoryCI, &pSRFactory);
```

When the optional FSR attributes are omitted, FSR compiles the shaders and creates the pipeline states at runtime.
When they are provided, the dearchiver must contain both named graphics pipeline states. FSR unpacks and caches a separate pair for every requested output format, overriding the first render target format during unpacking.

### Enumerating Available Variants

`SuperResolutionInfo::Provider` identifies DLSS, DirectSR, FSR or MetalFX independently of the
human-readable `Name` and the variant's `VariantId`. In particular, DirectSR exposes runtime GUIDs
and may wrap a driver-provided DLSS implementation; its provider is still
`SUPER_RESOLUTION_PROVIDER_DIRECTSR`. Select a provider using this field and pass the selected
`VariantId` to queries and creation. Do not classify variants by their display name.

Adding this field changes the enumeration structure layout and the factory IID. Rebuild consumers
and deploy their matching SuperResolution module together (Diligent API 256023).

Query the list of upscaler variants supported by the current device:

```cpp
Uint32 NumVariants = 0;
pSRFactory->EnumerateVariants(NumVariants, nullptr);

std::vector<SuperResolutionInfo> Variants(NumVariants);
pSRFactory->EnumerateVariants(NumVariants, Variants.data());

for (const auto& Variant : Variants)
{
    // Variant.Name       - human-readable name (e.g. "DLSS", "FSR")
    // Variant.VariantId  - unique identifier for creation
    // Variant.Type       - SUPER_RESOLUTION_TYPE_SPATIAL or SUPER_RESOLUTION_TYPE_TEMPORAL
}
```

### Querying Optimal Render Resolution

Before creating the upscaler, query the recommended input resolution:

```cpp
SuperResolutionSourceSettingsAttribs SourceAttribs;
SourceAttribs.VariantId        = SelectedVariant.VariantId;
SourceAttribs.OutputWidth      = SCDesc.Width;
SourceAttribs.OutputHeight     = SCDesc.Height;
SourceAttribs.OutputFormat     = TEX_FORMAT_R11G11B10_FLOAT
SourceAttribs.Flags            = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;
SourceAttribs.OptimizationType = SUPER_RESOLUTION_OPTIMIZATION_TYPE_BALANCED;

SuperResolutionSourceSettings SourceSettings;
if (pSRFactory->GetSourceSettings(SourceAttribs, SourceSettings) != SUPER_RESOLUTION_SOURCE_SETTINGS_STATUS_SUCCESS)
{
    // UNSUPPORTED: the optimization type is not available for this output resolution.
    // ERROR: the variant or the attributes are invalid, or the backend query failed.
}
```

### Creating the Upscaler

The upscaler must be recreated when the variant, optimization type, input resolution, or output resolution changes:

```cpp
SuperResolutionDesc SRDesc;
SRDesc.VariantId    = SelectedVariant.VariantId;
SRDesc.InputWidth   = SourceSettings.OptimalInputWidth;
SRDesc.InputHeight  = SourceSettings.OptimalInputHeight;
SRDesc.OutputWidth  = SCDesc.Width;
SRDesc.OutputHeight = SCDesc.Height;
SRDesc.Flags        = SUPER_RESOLUTION_FLAG_AUTO_EXPOSURE;
SRDesc.OptimizationType = SourceAttribs.OptimizationType;

if (SupportsSharpness)
    SRDesc.Flags = SRDesc.Flags | SUPER_RESOLUTION_FLAG_ENABLE_SHARPENING;

if (IsTemporalUpscaling)
{
    SRDesc.ColorFormat  = TEX_FORMAT_R11G11B10_FLOAT;
    SRDesc.OutputFormat = TEX_FORMAT_R11G11B10_FLOAT;
    SRDesc.DepthFormat  = TEX_FORMAT_R32_FLOAT;
    SRDesc.MotionFormat = TEX_FORMAT_RG16_FLOAT;
}
else
{
    SRDesc.ColorFormat  = TEX_FORMAT_RGBA8_UNORM_SRGB;
    SRDesc.OutputFormat = TEX_FORMAT_RGBA8_UNORM_SRGB;
}

RefCntAutoPtr<ISuperResolution> pSR;
pSRFactory->CreateSuperResolution(SRDesc, &pSR);
```

### Per-Frame Execution (Temporal)

For temporal upscaling, apply the jitter offset to the projection matrix before rendering the scene
(see [Jitter](#jitter) for details), then execute the upscaler on the **pre-tone-mapped HDR** color buffer:

```cpp
float2 Jitter = {};
pSR->GetJitterOffset(FrameIndex, Jitter.x, Jitter.y);

ExecuteSuperResolutionAttribs ExecAttribs;
ExecAttribs.pContext              = pContext;
ExecAttribs.pColorTextureSRV      = pRadianceSRV;      // HDR pre-tone-mapped color
ExecAttribs.pDepthTextureSRV      = pDepthSRV;
ExecAttribs.pMotionVectorsSRV     = pMotionVectorsSRV;
ExecAttribs.pOutputTextureView    = pOutputUAV;
ExecAttribs.JitterX               = Jitter.x;
ExecAttribs.JitterY               = Jitter.y;
ExecAttribs.MotionVectorScaleX    = -0.5f * static_cast<float>(InputWidth);
ExecAttribs.MotionVectorScaleY    = +0.5f * static_cast<float>(InputHeight);
ExecAttribs.CameraNear            = ZNear;
ExecAttribs.CameraFar             = ZFar;
ExecAttribs.CameraFovAngleVert    = YFov;
ExecAttribs.TimeDeltaInSeconds    = ElapsedTime;
ExecAttribs.Sharpness             = Sharpness;
ExecAttribs.ResetHistory          = ResetHistory;

if (!pSR->Execute(ExecAttribs))
{
    // The backend failed to create its internal state or rejected the command;
    // the output texture contents are undefined.
}
```

**`ResetHistory`** should be set to `True` when temporal history is no longer valid:

- First frame after creating or recreating the upscaler
- Camera cut or teleportation (abrupt camera position change)
- Switching between upscaler variants
- Any event that invalidates the correspondence between the current and previous frames

When history is reset, the upscaler discards accumulated temporal data and produces output
based solely on the current frame, which may temporarily reduce quality.

**Depth and camera notes:**

- `DepthFormat` in `SuperResolutionDesc` must be the **SRV-compatible format** (e.g. `TEX_FORMAT_R32_FLOAT`),
  not the depth-stencil format (e.g. `TEX_FORMAT_D32_FLOAT`). Use the format of the depth texture's
  shader resource view.
- In Direct3D, DLSS and FSR 3 read typeless 16-bit textures as half floats, so 16-bit depth buffers are copied to
  an internal `TEX_FORMAT_R16_UNORM` texture in every execution. Use 32-bit depth to avoid the copy.
- `CameraNear` and `CameraFar` assume depth Z values go from 0 at the near plane to 1 at the far plane.
  If using **reverse Z**, swap the two values so that `CameraNear` contains the far plane distance and
  `CameraFar` contains the near plane distance.

### Per-Frame Execution (Spatial)

For spatial upscaling, only the color texture and output are required. Execute after tone mapping:

```cpp
ExecuteSuperResolutionAttribs ExecAttribs;
ExecAttribs.pContext           = pContext;
ExecAttribs.pColorTextureSRV   = pToneMappedSRV;   // LDR tone-mapped color
ExecAttribs.pOutputTextureView = pOutputRTV;
ExecAttribs.Sharpness          = Sharpness;

pSR->Execute(ExecAttribs);
```

### Render Pipeline Order

The position of the super resolution pass in the rendering pipeline depends on the upscaling type:

**Temporal upscaling** (operates on HDR data, replaces TAA):

```
G-Buffer → Lighting → Super Resolution → Bloom → Tone Mapping → Gamma Correction
```

**Spatial upscaling** (operates on LDR data, after tone mapping):

```
G-Buffer → Lighting → TAA → Bloom → Tone Mapping → Super Resolution → Gamma Correction
```

## References

- [NVIDIA DLSS Programming Guide](https://github.com/NVIDIA/DLSS/blob/main/doc/DLSS_Programming_Guide_Release.pdf)
- [Microsoft DirectSR Specification](https://github.com/microsoft/DirectX-Specs/blob/master/DirectSR/DirectSR.md)
- [AMD FidelityFX Super Resolution](https://github.com/GPUOpen-Effects/FidelityFX-FSR/blob/master/docs/FidelityFX-FSR-Overview-Integration.pdf)
- [AMD FSR Upscaling 4](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/main/Kits/FidelityFX/docs/techniques/super-resolution-ml.md)
- [Apple MetalFX Documentation](https://developer.apple.com/documentation/metalfx)
