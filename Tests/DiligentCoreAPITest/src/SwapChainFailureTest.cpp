/*
 *  Copyright 2026 Diligent Graphics LLC
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 *  In no event and under no legal theory, whether in tort (including negligence),
 *  contract, or otherwise, unless required by applicable law (such as deliberate
 *  and grossly negligent acts) or agreed to in writing, shall any Contributor be
 *  liable for any damages, including any direct, indirect, special, incidental,
 *  or consequential damages of any character arising as a result of this License or
 *  out of the use or inability to use the software (including but not limited to damages
 *  for loss of goodwill, work stoppage, computer failure or malfunction, or any and
 *  all other commercial damages or losses), even if such Contributor has been advised
 *  of the possibility of such damages.
 */

#include "GPUTestingEnvironment.hpp"

#if PLATFORM_WIN32

#    if D3D11_SUPPORTED || D3D12_SUPPORTED
#        include "WinHPreface.h"
#        include <atlbase.h>
#        include <dxgi1_5.h>
#        include "WinHPostface.h"
#    endif
#    if D3D11_SUPPORTED
#        include <d3d11.h>
#        include "EngineFactoryD3D11.h"
#        include "SwapChainD3D11.h"
#    endif
#    if D3D12_SUPPORTED
#        include <d3d12.h>
#        include "EngineFactoryD3D12.h"
#        include "SwapChainD3D12.h"
#    endif
#    if VULKAN_SUPPORTED
#        include "EngineFactoryVk.h"
#    endif

#    include "gtest/gtest.h"

#    include "WinHPreface.h"
#    include <Windows.h>
#    include "WinHPostface.h"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

constexpr Uint32 kWidth  = 64;
constexpr Uint32 kHeight = 32;

// The number of errors depends on the backend and on the validation layers
constexpr int kMaxExpectedErrors = 64;

class ErrorAllowance
{
public:
    ErrorAllowance() { TestingEnvironment::SetErrorAllowance(kMaxExpectedErrors, "No worries, errors are expected: testing swap chain failure\n"); }
    ~ErrorAllowance() { TestingEnvironment::SetErrorAllowance(0); }
};

// These tests use a real window: the testing environment's offscreen swap chain
// does not exercise the swap chains of the backends.
class SwapChainFailureTest : public testing::Test
{
protected:
    void SetUp() override
    {
        const RENDER_DEVICE_TYPE DeviceType = GPUTestingEnvironment::GetInstance()->GetDevice()->GetDeviceInfo().Type;
        if (DeviceType != RENDER_DEVICE_TYPE_D3D11 && DeviceType != RENDER_DEVICE_TYPE_D3D12 && DeviceType != RENDER_DEVICE_TYPE_VULKAN)
            GTEST_SKIP() << "This test is only relevant for Direct3D11, Direct3D12 and Vulkan";

        m_Window = CreateWindowExW(0, L"STATIC", L"Swap chain failure test", WS_POPUP,
                                   0, 0, kWidth, kHeight, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
        ASSERT_NE(m_Window, nullptr);
    }

    void TearDown() override
    {
        if (m_Window == nullptr)
            return;

        GPUTestingEnvironment* pEnv = GPUTestingEnvironment::GetInstance();
        pEnv->GetDeviceContext()->Flush();
        pEnv->GetDeviceContext()->InvalidateState();
        m_pSwapChain.Release();
        pEnv->GetDeviceContext()->WaitForIdle();
        DestroyWindow(m_Window);
        pEnv->Reset();
    }

    void CreateSwapChain(TEXTURE_FORMAT DepthBufferFormat, bool AllowTearing = true)
    {
        GPUTestingEnvironment*  pEnv     = GPUTestingEnvironment::GetInstance();
        IRenderDevice*          pDevice  = pEnv->GetDevice();
        IDeviceContext*         pContext = pEnv->GetDeviceContext();
        const Win32NativeWindow Window{m_Window};

        SwapChainDesc Desc;
        Desc.Width             = kWidth;
        Desc.Height            = kHeight;
        Desc.ColorBufferFormat = TEX_FORMAT_RGBA8_UNORM;
        Desc.DepthBufferFormat = DepthBufferFormat;
        Desc.AllowTearing      = AllowTearing;

        m_pSwapChain.Release();
        switch (pDevice->GetDeviceInfo().Type)
        {
#    if D3D11_SUPPORTED
            case RENDER_DEVICE_TYPE_D3D11:
                RefCntAutoPtr<IEngineFactoryD3D11>{pDevice->GetEngineFactory(), IID_EngineFactoryD3D11}->CreateSwapChainD3D11(pDevice, pContext, Desc, FullScreenModeDesc{}, Window, &m_pSwapChain);
                break;
#    endif
#    if D3D12_SUPPORTED
            case RENDER_DEVICE_TYPE_D3D12:
                RefCntAutoPtr<IEngineFactoryD3D12>{pDevice->GetEngineFactory(), IID_EngineFactoryD3D12}->CreateSwapChainD3D12(pDevice, pContext, Desc, FullScreenModeDesc{}, Window, &m_pSwapChain);
                break;
#    endif
#    if VULKAN_SUPPORTED
            case RENDER_DEVICE_TYPE_VULKAN:
                RefCntAutoPtr<IEngineFactoryVk>{pDevice->GetEngineFactory(), IID_EngineFactoryVk}->CreateSwapChainVk(pDevice, pContext, Desc, Window, &m_pSwapChain);
                break;
#    endif
            default:
                UNEXPECTED("Unexpected device type");
        }
    }

    // Renders and presents a few frames
    void RenderFrames(Uint32 SyncInterval = 1)
    {
        ASSERT_NE(m_pSwapChain, nullptr);

        IDeviceContext*  pContext  = GPUTestingEnvironment::GetInstance()->GetDeviceContext();
        constexpr float  Color[]   = {0.25f, 0.5f, 0.75f, 1.0f};
        constexpr Uint32 NumFrames = 4;
        for (Uint32 Frame = 0; Frame < NumFrames; ++Frame)
        {
            ITextureView* pRTV = m_pSwapChain->GetCurrentBackBufferRTV();
            ITextureView* pDSV = m_pSwapChain->GetDepthBufferDSV();
            ASSERT_NE(pRTV, nullptr);
            ASSERT_NE(pDSV, nullptr);
            pContext->SetRenderTargets(1, &pRTV, pDSV, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            pContext->ClearRenderTarget(pRTV, Color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            pContext->ClearDepthStencil(pDSV, CLEAR_DEPTH_FLAG, 1.f, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
            m_pSwapChain->Present(SyncInterval);
        }
    }

    // Checks that a swap chain that could not be updated has no buffers and can be presented
    void VerifyNoBuffers()
    {
        constexpr Uint32 NumFrames = 4;
        for (Uint32 Frame = 0; Frame < NumFrames; ++Frame)
        {
            EXPECT_EQ(m_pSwapChain->GetCurrentBackBufferRTV(), nullptr);
            EXPECT_EQ(m_pSwapChain->GetDepthBufferDSV(), nullptr);
            m_pSwapChain->Present(1);
        }
    }

    static bool IsVulkan()
    {
        return GPUTestingEnvironment::GetInstance()->GetDevice()->GetDeviceInfo().IsVulkanDevice();
    }

    HWND                      m_Window = nullptr;
    RefCntAutoPtr<ISwapChain> m_pSwapChain;
};

TEST_F(SwapChainFailureTest, InvalidDepthFormat)
{
    if (IsVulkan())
        GTEST_SKIP() << "Vulkan does not have to reject an invalid depth buffer format";

    {
        ErrorAllowance AllowErrors;
        CreateSwapChain(TEX_FORMAT_RGBA8_UNORM);
        EXPECT_EQ(m_pSwapChain, nullptr);
    }

    // The failed swap chain must not keep the window in use
    CreateSwapChain(TEX_FORMAT_D32_FLOAT);
    RenderFrames();
}

TEST_F(SwapChainFailureTest, PendingCommands)
{
    if (IsVulkan())
        GTEST_SKIP() << "Vulkan does not have to reject an invalid depth buffer format";

    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();

    BufferDesc BuffDesc;
    BuffDesc.Name      = "Swap chain failure test buffer";
    BuffDesc.Size      = 256;
    BuffDesc.BindFlags = BIND_VERTEX_BUFFER;
    RefCntAutoPtr<IBuffer> pSrcBuffer, pDstBuffer;
    pEnv->GetDevice()->CreateBuffer(BuffDesc, nullptr, &pSrcBuffer);
    pEnv->GetDevice()->CreateBuffer(BuffDesc, nullptr, &pDstBuffer);
    ASSERT_NE(pSrcBuffer, nullptr);
    ASSERT_NE(pDstBuffer, nullptr);
    pContext->CopyBuffer(pSrcBuffer, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                         pDstBuffer, 0, BuffDesc.Size, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    // The buffer must be kept alive until the command is executed
    pSrcBuffer.Release();

    {
        ErrorAllowance AllowErrors;
        CreateSwapChain(TEX_FORMAT_RGBA8_UNORM);
        EXPECT_EQ(m_pSwapChain, nullptr);
    }
    pContext->WaitForIdle();
}

TEST_F(SwapChainFailureTest, InvalidSize)
{
    if (IsVulkan())
        GTEST_SKIP() << "The size of a Vulkan swap chain is defined by the window";

    CreateSwapChain(TEX_FORMAT_D32_FLOAT);
    ASSERT_NO_FATAL_FAILURE(RenderFrames());

    {
        ErrorAllowance AllowErrors;
        // Exceeds the maximum texture dimension
        m_pSwapChain->Resize(kWidth * 1024, kHeight);
    }
    VerifyNoBuffers();

    m_pSwapChain->Resize(kWidth, kHeight);
    RenderFrames();
}

TEST_F(SwapChainFailureTest, RetrySameSize)
{
    if (IsVulkan())
        GTEST_SKIP() << "A Vulkan swap chain can be recreated while its back buffers are referenced";

    CreateSwapChain(TEX_FORMAT_D32_FLOAT);
    ASSERT_NO_FATAL_FAILURE(RenderFrames());

    // DXGI can't resize the buffers while there are references to them
    RefCntAutoPtr<ITextureView> pBackBufferRTV{m_pSwapChain->GetCurrentBackBufferRTV()};
    {
        ErrorAllowance AllowErrors;
        m_pSwapChain->Resize(kWidth * 2, kHeight);
    }
    VerifyNoBuffers();
    pBackBufferRTV.Release();

    // The size is the same, but the swap chain must try again
    m_pSwapChain->Resize(kWidth * 2, kHeight);
    ASSERT_NO_FATAL_FAILURE(RenderFrames());
    EXPECT_EQ(m_pSwapChain->GetCurrentBackBufferRTV()->GetTexture()->GetDesc().Width, kWidth * 2);
}

TEST_F(SwapChainFailureTest, WindowInUse)
{
    CreateSwapChain(TEX_FORMAT_D32_FLOAT);
    ASSERT_NO_FATAL_FAILURE(RenderFrames());

    RefCntAutoPtr<ISwapChain> pFirstSwapChain = std::move(m_pSwapChain);
    {
        ErrorAllowance AllowErrors;
        CreateSwapChain(TEX_FORMAT_D32_FLOAT);
    }
    if (m_pSwapChain)
        GTEST_SKIP() << "The driver allows multiple swap chains for the same window";

    // The failure must not affect the existing swap chain.
    // Note that the test can't detect the leak of the Vulkan surface by the failed swap chain: the validation
    // layers only print it when the instance is destroyed, as the message callback has already been removed.
    m_pSwapChain = std::move(pFirstSwapChain);
    RenderFrames();
}

class SwapChainTearingTest : public SwapChainFailureTest
{
protected:
    void Test(bool AllowTearing)
    {
        CreateSwapChain(TEX_FORMAT_D32_FLOAT, AllowTearing);
        ASSERT_NE(m_pSwapChain, nullptr);
        EXPECT_EQ(m_pSwapChain->GetDesc().AllowTearing, AllowTearing);
        VerifyDXGIFlags(AllowTearing);

        // Switch VSync on and off. Vulkan recreates the swap chain every time.
        for (Uint32 SyncInterval : {0u, 1u, 0u})
            ASSERT_NO_FATAL_FAILURE(RenderFrames(SyncInterval));

        // The buffers must be resized with the same flags
        m_pSwapChain->Resize(kWidth * 2, kHeight);
        ASSERT_NO_FATAL_FAILURE(RenderFrames(0));
        VerifyDXGIFlags(AllowTearing);
    }

private:
    void VerifyDXGIFlags(bool AllowTearing)
    {
#    if D3D11_SUPPORTED || D3D12_SUPPORTED
        CComPtr<IDXGISwapChain> pDXGISwapChain;
#        if D3D11_SUPPORTED
        if (RefCntAutoPtr<ISwapChainD3D11> pSwapChainD3D11{m_pSwapChain, IID_SwapChainD3D11})
            pDXGISwapChain = pSwapChainD3D11->GetDXGISwapChain();
#        endif
#        if D3D12_SUPPORTED
        if (RefCntAutoPtr<ISwapChainD3D12> pSwapChainD3D12{m_pSwapChain, IID_SwapChainD3D12})
            pDXGISwapChain = pSwapChainD3D12->GetDXGISwapChain();
#        endif
        if (!pDXGISwapChain)
            return;

        CComPtr<IDXGIFactory5> pFactory5;
        BOOL                   TearingSupported = FALSE;
        if (SUCCEEDED(pDXGISwapChain->GetParent(IID_PPV_ARGS(&pFactory5))))
            pFactory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &TearingSupported, sizeof(TearingSupported));

        DXGI_SWAP_CHAIN_DESC Desc{};
        ASSERT_TRUE(SUCCEEDED(pDXGISwapChain->GetDesc(&Desc)));
        EXPECT_EQ((Desc.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0, AllowTearing && TearingSupported);
#    endif
    }
};

TEST_F(SwapChainTearingTest, TearingAllowed)
{
    Test(true);
}

TEST_F(SwapChainTearingTest, TearingNotAllowed)
{
    Test(false);
}

} // namespace

#endif
