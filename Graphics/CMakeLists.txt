cmake_minimum_required (VERSION 3.10)

set(DLL_REL_SUFFIX _${ARCH}r)
set(DLL_DBG_SUFFIX _${ARCH}d)

add_library(Diligent-GraphicsEngineInterface INTERFACE)
target_include_directories(Diligent-GraphicsEngineInterface
INTERFACE
    GraphicsEngine/interface
)
target_link_libraries(Diligent-GraphicsEngineInterface
INTERFACE
    Diligent-Primitives
    Diligent-PublicBuildSettings
)

# SuperResolution enables FFX. Reset it here, as that directory may be skipped.
set(DILIGENT_FFX_SUPPORTED FALSE CACHE INTERNAL "AMD FSR SDK (FidelityFX API) is not supported")
set(DILIGENT_DLSS_SUPPORTED FALSE CACHE INTERNAL "NGX DLSS support")
set(RAY_RECONSTRUCTION_SUPPORTED FALSE CACHE INTERNAL "Ray reconstruction support")
if(PLATFORM_WIN32 AND NOT MINGW_BUILD AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT DILIGENT_NO_DLSS)
    if(D3D11_SUPPORTED OR D3D12_SUPPORTED OR VULKAN_SUPPORTED)
        set(DILIGENT_DLSS_SUPPORTED TRUE CACHE INTERNAL "NGX DLSS support")
    endif()
    if(NOT DILIGENT_NO_RAY_RECONSTRUCTION AND (D3D12_SUPPORTED OR VULKAN_SUPPORTED))
        set(RAY_RECONSTRUCTION_SUPPORTED TRUE CACHE INTERNAL "Ray reconstruction support")
    endif()
elseif(PLATFORM_LINUX AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND VULKAN_SUPPORTED AND NOT DILIGENT_NO_DLSS)
    # NVIDIA ships the NGX loader and the DLSS runtimes for Linux x86_64 only, and NGX on Linux runs on Vulkan.
    set(DILIGENT_DLSS_SUPPORTED TRUE CACHE INTERNAL "NGX DLSS support")
    if(NOT DILIGENT_NO_RAY_RECONSTRUCTION)
        set(RAY_RECONSTRUCTION_SUPPORTED TRUE CACHE INTERNAL "Ray reconstruction support")
    endif()
endif()
if(DILIGENT_DLSS_SUPPORTED AND (SUPER_RESOLUTION_SUPPORTED OR RAY_RECONSTRUCTION_SUPPORTED))
    add_subdirectory(NGX)
endif()

add_subdirectory(GraphicsAccessories)
add_subdirectory(GraphicsEngine)

if(GL_SUPPORTED OR GLES_SUPPORTED OR VULKAN_SUPPORTED)
    add_subdirectory(HLSL2GLSLConverterLib)
endif()

add_subdirectory(ShaderTools)

if(D3D12_SUPPORTED OR VULKAN_SUPPORTED OR METAL_SUPPORTED)
    add_subdirectory(GraphicsEngineNextGenBase)
endif()

if(D3D11_SUPPORTED OR D3D12_SUPPORTED)
    add_subdirectory(GraphicsEngineD3DBase)
endif()

if(D3D11_SUPPORTED)
    add_subdirectory(GraphicsEngineD3D11)
endif()

if(D3D12_SUPPORTED)
    add_subdirectory(GraphicsEngineD3D12)
endif()

if(VULKAN_SUPPORTED)
    add_subdirectory(GraphicsEngineVulkan)
endif()

if(GL_SUPPORTED OR GLES_SUPPORTED)
    add_subdirectory(GraphicsEngineOpenGL)
endif()

if (WEBGPU_SUPPORTED)
    add_subdirectory(GraphicsEngineWebGPU)
endif()

if(ARCHIVER_SUPPORTED)
    add_subdirectory(Archiver)
endif()

add_subdirectory(GraphicsTools)

if(SUPER_RESOLUTION_SUPPORTED)
    add_subdirectory(SuperResolution)
endif()
if(RAY_RECONSTRUCTION_SUPPORTED)
    add_subdirectory(RayReconstruction)
endif()
