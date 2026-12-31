/*
 *  Copyright 2019-2026 Diligent Graphics LLC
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
#include "TestingSwapChainBase.hpp"

#include <cstring>
#include <vector>

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

TEST(ResourceStateTest, DiscardResource)
{
    auto* pEnv     = GPUTestingEnvironment::GetInstance();
    auto* pDevice  = pEnv->GetDevice();
    auto* pContext = pEnv->GetDeviceContext();

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    TextureDesc TexDesc;
    TexDesc.Name      = "DiscardResource test texture";
    TexDesc.Type      = RESOURCE_DIM_TEX_2D;
    TexDesc.Width     = 256;
    TexDesc.Height    = 256;
    TexDesc.BindFlags = BIND_RENDER_TARGET | BIND_UNORDERED_ACCESS;
    TexDesc.Format    = TEX_FORMAT_RGBA8_UNORM;

    RefCntAutoPtr<ITexture> pTexture;
    pDevice->CreateTexture(TexDesc, nullptr, &pTexture);
    ASSERT_NE(pTexture, nullptr);

    {
        const StateTransitionDesc Barrier{pTexture, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_RENDER_TARGET, STATE_TRANSITION_FLAG_UPDATE_STATE | STATE_TRANSITION_FLAG_DISCARD_CONTENT};
        pContext->TransitionResourceState(Barrier);
    }

    ITextureView* pRTV = pTexture->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    pContext->SetRenderTargets(1, &pRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_VERIFY);

    const float ClearColor[] = {0.4f, 0.1f, 0.2f, 1.f};
    pContext->ClearRenderTarget(pRTV, ClearColor, RESOURCE_STATE_TRANSITION_MODE_VERIFY);

    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    {
        const StateTransitionDesc Barrier{pTexture, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_UNORDERED_ACCESS, STATE_TRANSITION_FLAG_UPDATE_STATE | STATE_TRANSITION_FLAG_DISCARD_CONTENT};
        pContext->TransitionResourceState(Barrier);
    }

    pContext->Flush();
}

TEST(ResourceStateTest, DiscardSubresource)
{
    auto*       pEnv       = GPUTestingEnvironment::GetInstance();
    auto*       pDevice    = pEnv->GetDevice();
    auto*       pContext   = pEnv->GetDeviceContext();
    const auto& DeviceInfo = pDevice->GetDeviceInfo();
    if (DeviceInfo.Type != RENDER_DEVICE_TYPE_D3D12 && DeviceInfo.Type != RENDER_DEVICE_TYPE_VULKAN)
        GTEST_SKIP() << "Subresource state transitions are only supported in D3D12 and Vulkan backends";

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    TextureDesc TexDesc;
    TexDesc.Name      = "DiscardSubresource test texture";
    TexDesc.Type      = RESOURCE_DIM_TEX_2D_ARRAY;
    TexDesc.Width     = 256;
    TexDesc.Height    = 256;
    TexDesc.ArraySize = 8;
    TexDesc.MipLevels = 5;
    TexDesc.BindFlags = BIND_RENDER_TARGET | BIND_UNORDERED_ACCESS;
    TexDesc.Format    = TEX_FORMAT_RGBA8_UNORM;

    RefCntAutoPtr<ITexture> pTexture;
    pDevice->CreateTexture(TexDesc, nullptr, &pTexture);
    ASSERT_NE(pTexture, nullptr);

    RefCntAutoPtr<ITextureView> pRTV;
    {
        TextureViewDesc ViewDesc{"Subresource RTV", TEXTURE_VIEW_RENDER_TARGET, RESOURCE_DIM_TEX_2D_ARRAY};
        ViewDesc.FirstArraySlice = 4;
        ViewDesc.NumArraySlices  = 3;
        ViewDesc.MostDetailedMip = 2;
        pTexture->CreateView(ViewDesc, &pRTV);
        ASSERT_NE(pRTV, nullptr);
    }

    StateTransitionDesc Barrier{pTexture, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_RENDER_TARGET, STATE_TRANSITION_FLAG_DISCARD_CONTENT};
    Barrier.FirstArraySlice = 3;
    Barrier.ArraySliceCount = 4;
    Barrier.FirstMipLevel   = 1;
    Barrier.MipLevelsCount  = 3;
    pContext->TransitionResourceState(Barrier);

    ITextureView* ppRTVs[] = {pRTV};
    pContext->SetRenderTargets(1, ppRTVs, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    const float ClearColor[] = {0.4f, 0.1f, 0.2f, 1.f};
    pContext->ClearRenderTarget(pRTV, ClearColor, RESOURCE_STATE_TRANSITION_MODE_NONE);

    pContext->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);

    pTexture->SetState(RESOURCE_STATE_UNKNOWN);
    Barrier.OldState = RESOURCE_STATE_RENDER_TARGET;
    Barrier.NewState = RESOURCE_STATE_UNORDERED_ACCESS;
    pContext->TransitionResourceState(Barrier);

    pContext->Flush();
}

// Checks that the state transitions at the end of a command list are not lost
TEST(ResourceStateTest, TransitionAtEndOfCommandList)
{
    auto* pEnv     = GPUTestingEnvironment::GetInstance();
    auto* pDevice  = pEnv->GetDevice();
    auto* pContext = pEnv->GetDeviceContext();
    if (pEnv->GetNumDeferredContexts() == 0)
        GTEST_SKIP() << "Deferred contexts are not supported by this device";

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    constexpr Uint32 TexSize = 64;

    std::vector<Uint32> Expected(size_t{TexSize} * size_t{TexSize});
    for (size_t i = 0; i < Expected.size(); ++i)
        Expected[i] = static_cast<Uint32>(i * 7919u);

    TextureDesc TexDesc;
    TexDesc.Name      = "TransitionAtEndOfCommandList test texture";
    TexDesc.Type      = RESOURCE_DIM_TEX_2D;
    TexDesc.Width     = TexSize;
    TexDesc.Height    = TexSize;
    TexDesc.BindFlags = BIND_SHADER_RESOURCE;
    TexDesc.Format    = TEX_FORMAT_R32_UINT;

    TextureSubResData SubresData{Expected.data(), Uint64{TexSize} * sizeof(Uint32)};
    TextureData       InitData{&SubresData, 1};

    RefCntAutoPtr<ITexture> pTexture;
    pDevice->CreateTexture(TexDesc, &InitData, &pTexture);
    ASSERT_NE(pTexture, nullptr);

    TexDesc.Name           = "TransitionAtEndOfCommandList staging texture";
    TexDesc.Usage          = USAGE_STAGING;
    TexDesc.BindFlags      = BIND_NONE;
    TexDesc.CPUAccessFlags = CPU_ACCESS_READ;

    RefCntAutoPtr<ITexture> pStaging;
    pDevice->CreateTexture(TexDesc, nullptr, &pStaging);
    ASSERT_NE(pStaging, nullptr);

    // Put the texture into a state that differs from the one the command list transitions it to.
    pContext->TransitionResourceState({pTexture, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE});
    pContext->Flush();

    IDeviceContext* pDeferredCtx = pEnv->GetDeferredContext(0);
    pDeferredCtx->Begin(0);
    pDeferredCtx->TransitionResourceState({pTexture, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_COPY_SOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE});

    RefCntAutoPtr<ICommandList> pCmdList;
    pDeferredCtx->FinishCommandList(&pCmdList);
    ASSERT_NE(pCmdList, nullptr);

    ICommandList* ppCmdLists[] = {pCmdList};
    pContext->ExecuteCommandLists(1, ppCmdLists);
    pCmdList.Release();
    pDeferredCtx->FinishFrame();

    // The texture must already be in the copy source state
    CopyTextureAttribs CopyAttribs{pTexture, RESOURCE_STATE_TRANSITION_MODE_VERIFY, pStaging, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    pContext->CopyTexture(CopyAttribs);
    pContext->WaitForIdle();

    MappedTextureSubresource Mapped;
    pContext->MapTextureSubresource(pStaging, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, Mapped);
    ASSERT_NE(Mapped.pData, nullptr);
    for (Uint32 y = 0; y < TexSize; ++y)
    {
        const Uint8* pRow = static_cast<const Uint8*>(Mapped.pData) + size_t{y} * static_cast<size_t>(Mapped.Stride);
        EXPECT_EQ(std::memcmp(&Expected[size_t{y} * size_t{TexSize}], pRow, size_t{TexSize} * sizeof(Uint32)), 0) << "Row " << y;
    }
    pContext->UnmapTextureSubresource(pStaging, 0, 0);
}

TEST(ResourceStateTest, EmptyCommandList)
{
    auto* pEnv     = GPUTestingEnvironment::GetInstance();
    auto* pContext = pEnv->GetDeviceContext();
    if (pEnv->GetNumDeferredContexts() == 0)
        GTEST_SKIP() << "Deferred contexts are not supported by this device";

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    IDeviceContext* pDeferredCtx = pEnv->GetDeferredContext(0);
    pDeferredCtx->Begin(0);

    RefCntAutoPtr<ICommandList> pCmdList;
    pDeferredCtx->FinishCommandList(&pCmdList);
    ASSERT_NE(pCmdList, nullptr);

    ICommandList* ppCmdLists[] = {pCmdList};
    pContext->ExecuteCommandLists(1, ppCmdLists);
    pCmdList.Release();
    pDeferredCtx->FinishFrame();
    pContext->WaitForIdle();
}

} // namespace
