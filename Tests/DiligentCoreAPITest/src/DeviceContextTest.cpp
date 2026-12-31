/*
 *  Copyright 2019-2022 Diligent Graphics LLC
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

#include <array>
#include <cstring>

#include "DynamicBuffer.hpp"
#include "GPUTestingEnvironment.hpp"

#include "gtest/gtest.h"

using namespace Diligent;
using namespace Diligent::Testing;

namespace
{

TEST(DeviceContextTest, DebugGroups)
{
    auto* pEnv = GPUTestingEnvironment::GetInstance();
    auto* pCtx = pEnv->GetDeviceContext();

    pCtx->BeginDebugGroup("Test group");
    pCtx->InsertDebugLabel("Debug Label");
    pCtx->EndDebugGroup();

    constexpr float Color[] = {0.25, 0.5, 0.75, 1.0};
    pCtx->BeginDebugGroup("Test group with color", Color);
    pCtx->InsertDebugLabel("Debug Label with color", Color);
    pCtx->EndDebugGroup();
}

// Repeated waits cover both empty submissions and reuse of the backend's completion
// event. Check fence completion before mapping to catch query results that are
// still pending after the idle wait. Nonblocking readback ensures WaitForIdle
// itself completes each GPU copy.
TEST(DeviceContextTest, WaitForIdleReadback)
{
    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    std::array<Uint32, 1024> Expected{};
    BufferDesc               Desc;
    Desc.Name      = "WaitForIdle source buffer";
    Desc.Size      = sizeof(Expected);
    Desc.Usage     = USAGE_DEFAULT;
    Desc.BindFlags = BIND_UNIFORM_BUFFER;
    RefCntAutoPtr<IBuffer> pSource;
    pDevice->CreateBuffer(Desc, nullptr, &pSource);
    ASSERT_NE(pSource, nullptr);

    Desc.Name           = "WaitForIdle readback buffer";
    Desc.Usage          = USAGE_STAGING;
    Desc.BindFlags      = BIND_NONE;
    Desc.CPUAccessFlags = CPU_ACCESS_READ;
    RefCntAutoPtr<IBuffer> pReadback;
    pDevice->CreateBuffer(Desc, nullptr, &pReadback);
    ASSERT_NE(pReadback, nullptr);

    FenceDesc FenceCI;
    FenceCI.Name = "WaitForIdle readback fence";
    RefCntAutoPtr<IFence> pFence;
    pDevice->CreateFence(FenceCI, &pFence);
    ASSERT_NE(pFence, nullptr);

    for (Uint32 Iteration = 0; Iteration < 32; ++Iteration)
    {
        SCOPED_TRACE(Iteration);
        pContext->WaitForIdle();

        for (Uint32 i = 0; i < Expected.size(); ++i)
            Expected[i] = (Iteration + 1) * 1024 + i;

        pContext->UpdateBuffer(pSource, 0, Desc.Size, Expected.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        pContext->CopyBuffer(pSource, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                             pReadback, 0, Desc.Size, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        const Uint64 FenceValue = Uint64{Iteration} + 1;
        pContext->EnqueueSignal(pFence, FenceValue);
        pContext->WaitForIdle();
        EXPECT_EQ(pFence->GetCompletedValue(), FenceValue);

        void* pData = nullptr;
        pContext->MapBuffer(pReadback, MAP_READ, MAP_FLAG_DO_NOT_WAIT, pData);
        ASSERT_NE(pData, nullptr);
        std::array<Uint32, 1024> Actual{};
        std::memcpy(Actual.data(), pData, sizeof(Actual));
        pContext->UnmapBuffer(pReadback, MAP_READ);
        EXPECT_EQ(Actual, Expected);
    }
}


// A fence signaled only after the second submission may complete its readback
// before the first submission's mapping callback runs. Draining older callbacks
// must not replace the latest data, including when staging buffers are reused.
TEST(DeviceContextTest, ReadbackPreservesLatestSubmission)
{
    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    // Keep both copies pending during submission so that a targeted fence wait
    // can deliver the newer mapping before ordinary event processing runs the older one.
    BufferDesc BackgroundDesc;
    BackgroundDesc.Name = "Readback ordering background copy";
    BackgroundDesc.Size = 4u << 20;
    RefCntAutoPtr<IBuffer> pBackgroundSource;
    RefCntAutoPtr<IBuffer> pBackgroundDestination;
    pDevice->CreateBuffer(BackgroundDesc, nullptr, &pBackgroundSource);
    pDevice->CreateBuffer(BackgroundDesc, nullptr, &pBackgroundDestination);
    ASSERT_NE(pBackgroundSource, nullptr);
    ASSERT_NE(pBackgroundDestination, nullptr);

    std::array<Uint32, 1024> Expected{};
    BufferDesc               Desc;
    Desc.Name      = "Ordered readback source";
    Desc.Size      = sizeof(Expected);
    Desc.BindFlags = BIND_UNIFORM_BUFFER;
    RefCntAutoPtr<IBuffer> pSource;
    pDevice->CreateBuffer(Desc, nullptr, &pSource);
    ASSERT_NE(pSource, nullptr);

    Desc.Name           = "Ordered readback staging buffer";
    Desc.Usage          = USAGE_STAGING;
    Desc.BindFlags      = BIND_NONE;
    Desc.CPUAccessFlags = CPU_ACCESS_READ;
    RefCntAutoPtr<IBuffer> pReadback;
    pDevice->CreateBuffer(Desc, nullptr, &pReadback);
    ASSERT_NE(pReadback, nullptr);

    FenceDesc FenceCI;
    FenceCI.Name = "Latest readback fence";
    RefCntAutoPtr<IFence> pFence;
    pDevice->CreateFence(FenceCI, &pFence);
    ASSERT_NE(pFence, nullptr);

    const auto SubmitCopy = [&](Uint32 Value) {
        Expected.fill(Value);
        pContext->UpdateBuffer(pSource, 0, Desc.Size, Expected.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        pContext->CopyBuffer(pSource, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                             pReadback, 0, Desc.Size, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    };
    const auto CheckReadback = [&](const char* Stage) {
        SCOPED_TRACE(Stage);
        void* pData = nullptr;
        pContext->MapBuffer(pReadback, MAP_READ, MAP_FLAG_DO_NOT_WAIT, pData);
        ASSERT_NE(pData, nullptr);
        std::array<Uint32, 1024> Actual{};
        std::memcpy(Actual.data(), pData, sizeof(Actual));
        pContext->UnmapBuffer(pReadback, MAP_READ);
        EXPECT_EQ(Actual, Expected);
    };

    for (Uint32 Iteration = 0; Iteration < 8; ++Iteration)
    {
        SCOPED_TRACE(Iteration);
        for (Uint32 Copy = 0; Copy < 64; ++Copy)
        {
            pContext->CopyBuffer(pBackgroundSource, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                 pBackgroundDestination, 0, BackgroundDesc.Size, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        }
        SubmitCopy(0x11110000u + Iteration);
        pContext->Flush();
        SubmitCopy(0x22220000u + Iteration);
        const Uint64 FenceValue = Uint64{Iteration} + 1;
        pContext->EnqueueSignal(pFence, FenceValue);
        pContext->Flush();
        pFence->Wait(FenceValue);
        EXPECT_EQ(pFence->GetCompletedValue(), FenceValue);
        CheckReadback("After waiting for the latest submission");

        // Process pending callbacks, then ensure all older readbacks have finished.
        pContext->Flush();
        CheckReadback("After processing pending callbacks");
        pContext->WaitForIdle();
        CheckReadback("After draining all readbacks");
    }
}


void CreateCopyBuffers(IRenderDevice* pDevice, Uint64 Size, Uint64 ImmediateContextMask, IBuffer** ppSource, IBuffer** ppReadback)
{
    BufferDesc Desc;
    Desc.Name                 = "Device context test source buffer";
    Desc.Size                 = Size;
    Desc.Usage                = USAGE_DEFAULT;
    Desc.BindFlags            = BIND_UNIFORM_BUFFER;
    Desc.ImmediateContextMask = ImmediateContextMask;
    pDevice->CreateBuffer(Desc, nullptr, ppSource);

    Desc.Name           = "Device context test readback buffer";
    Desc.Usage          = USAGE_STAGING;
    Desc.BindFlags      = BIND_NONE;
    Desc.CPUAccessFlags = CPU_ACCESS_READ;
    pDevice->CreateBuffer(Desc, nullptr, ppReadback);
}

using CopyTestData = std::array<Uint32, 256>;

CopyTestData GetCopyTestData(Uint32 FirstValue)
{
    CopyTestData Data{};
    for (Uint32 i = 0; i < Data.size(); ++i)
        Data[i] = FirstValue + i;
    return Data;
}

void RecordCopy(IDeviceContext* pContext, IBuffer* pSource, IBuffer* pReadback, const CopyTestData& Data)
{
    pContext->UpdateBuffer(pSource, 0, sizeof(Data), Data.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->CopyBuffer(pSource, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                         pReadback, 0, sizeof(Data), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

// The GPU must have finished the copy
void CheckReadback(IDeviceContext* pContext, IBuffer* pReadback, const CopyTestData& Expected)
{
    void* pData = nullptr;
    pContext->MapBuffer(pReadback, MAP_READ, MAP_FLAG_DO_NOT_WAIT, pData);
    ASSERT_NE(pData, nullptr);
    CopyTestData Actual{};
    std::memcpy(Actual.data(), pData, sizeof(Actual));
    pContext->UnmapBuffer(pReadback, MAP_READ);
    EXPECT_EQ(Expected, Actual);
}

// InvalidateState() must only reset the cached state. The commands that have already been
// recorded must be executed by the next flush, even if no other commands are recorded after them.
TEST(DeviceContextTest, InvalidateStateKeepsCommands)
{
    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    RefCntAutoPtr<IBuffer> pSource;
    RefCntAutoPtr<IBuffer> pReadback;
    CreateCopyBuffers(pDevice, sizeof(CopyTestData), 1, &pSource, &pReadback);
    ASSERT_NE(pSource, nullptr);
    ASSERT_NE(pReadback, nullptr);

    for (Uint32 Iteration = 0; Iteration < 4; ++Iteration)
    {
        SCOPED_TRACE(Iteration);
        const CopyTestData Data = GetCopyTestData((Iteration + 1) * 1024);
        RecordCopy(pContext, pSource, pReadback, Data);
        pContext->InvalidateState();
        pContext->WaitForIdle();
        CheckReadback(pContext, pReadback, Data);
    }
}

// Same as above, but the context is invalidated while render targets are bound and cleared.
TEST(DeviceContextTest, InvalidateStateKeepsClears)
{
    GPUTestingEnvironment* pEnv     = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice  = pEnv->GetDevice();
    IDeviceContext*        pContext = pEnv->GetDeviceContext();

    if (pDevice->GetDeviceInfo().IsWebGPUDevice())
        GTEST_SKIP() << "InvalidateState() currently discards pending clears in WebGPU";

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    TextureDesc Desc;
    Desc.Name      = "Device context test render target";
    Desc.Type      = RESOURCE_DIM_TEX_2D;
    Desc.Width     = 16;
    Desc.Height    = 16;
    Desc.Format    = TEX_FORMAT_RGBA8_UNORM;
    Desc.BindFlags = BIND_RENDER_TARGET;
    RefCntAutoPtr<ITexture> pRenderTarget;
    pDevice->CreateTexture(Desc, nullptr, &pRenderTarget);
    ASSERT_NE(pRenderTarget, nullptr);

    Desc.Name           = "Device context test staging texture";
    Desc.Usage          = USAGE_STAGING;
    Desc.BindFlags      = BIND_NONE;
    Desc.CPUAccessFlags = CPU_ACCESS_READ;
    RefCntAutoPtr<ITexture> pStagingTexture;
    pDevice->CreateTexture(Desc, nullptr, &pStagingTexture);
    ASSERT_NE(pStagingTexture, nullptr);

    ITextureView* pRTV         = pRenderTarget->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    const float   ClearColor[] = {1.f, 0.f, 1.f, 0.f};
    pContext->SetRenderTargets(1, &pRTV, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->ClearRenderTarget(pRTV, ClearColor, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    pContext->InvalidateState();

    CopyTextureAttribs CopyAttribs{pRenderTarget, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                                   pStagingTexture, RESOURCE_STATE_TRANSITION_MODE_TRANSITION};
    pContext->CopyTexture(CopyAttribs);
    pContext->InvalidateState();
    pContext->WaitForIdle();

    MappedTextureSubresource MappedData;
    pContext->MapTextureSubresource(pStagingTexture, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, MappedData);
    ASSERT_NE(MappedData.pData, nullptr);
    const std::array<Uint8, 4> Expected{255, 0, 255, 0};
    std::array<Uint8, 4>       Actual{};
    std::memcpy(Actual.data(), MappedData.pData, sizeof(Actual));
    pContext->UnmapTextureSubresource(pStagingTexture, 0, 0);
    EXPECT_EQ(Expected, Actual);
}

// A deferred context can start recording commands for another queue before the previous
// command list is executed. The command buffers must not be reused for the wrong queue:
// in Vulkan, the validation layer reports an error that fails the test.
TEST(DeviceContextTest, DeferredContextWithDifferentQueues)
{
    GPUTestingEnvironment* pEnv    = GPUTestingEnvironment::GetInstance();
    IRenderDevice*         pDevice = pEnv->GetDevice();

    if (pEnv->GetNumDeferredContexts() == 0)
        GTEST_SKIP() << "Deferred contexts are not supported by this device";

    std::array<IDeviceContext*, 2> pImmediateCtxs{pEnv->GetDeviceContext(0), nullptr};
    for (Uint32 i = 1; i < pEnv->GetNumImmediateContexts() && pImmediateCtxs[1] == nullptr; ++i)
    {
        if (pEnv->GetDeviceContext(i)->GetDesc().QueueId != pImmediateCtxs[0]->GetDesc().QueueId)
            pImmediateCtxs[1] = pEnv->GetDeviceContext(i);
    }
    if (pImmediateCtxs[1] == nullptr)
        GTEST_SKIP() << "This device does not have contexts with different queues";

    GPUTestingEnvironment::ScopedReset EnvironmentAutoReset;

    // Use a new context: command buffers that other tests have left in the pools of
    // an existing one would be reused first and could hide the problem.
    RefCntAutoPtr<IDeviceContext> pDeferredCtx;
    pDevice->CreateDeferredContext(&pDeferredCtx);
    ASSERT_NE(pDeferredCtx, nullptr);

    std::array<RefCntAutoPtr<IBuffer>, 2> pSources;
    std::array<RefCntAutoPtr<IBuffer>, 2> pReadbacks;
    for (size_t i = 0; i < pImmediateCtxs.size(); ++i)
    {
        CreateCopyBuffers(pDevice, sizeof(CopyTestData), Uint64{1} << pImmediateCtxs[i]->GetDesc().ContextId, &pSources[i], &pReadbacks[i]);
        ASSERT_NE(pSources[i], nullptr);
        ASSERT_NE(pReadbacks[i], nullptr);
    }

    for (Uint32 Iteration = 0; Iteration < 4; ++Iteration)
    {
        SCOPED_TRACE(Iteration);

        std::array<CopyTestData, 2>                Data;
        std::array<RefCntAutoPtr<ICommandList>, 2> pCmdLists;
        for (Uint32 i = 0; i < pImmediateCtxs.size(); ++i)
        {
            Data[i] = GetCopyTestData((Iteration * 2 + i + 1) * 1024);
            pDeferredCtx->Begin(pImmediateCtxs[i]->GetDesc().ContextId);
            RecordCopy(pDeferredCtx, pSources[i], pReadbacks[i], Data[i]);
            pDeferredCtx->FinishCommandList(&pCmdLists[i]);
            ASSERT_NE(pCmdLists[i], nullptr);
        }

        for (size_t i = 0; i < pImmediateCtxs.size(); ++i)
        {
            ICommandList* pCmdList = pCmdLists[i];
            pImmediateCtxs[i]->ExecuteCommandLists(1, &pCmdList);
            pCmdLists[i].Release();
        }
        pDeferredCtx->FinishFrame();

        for (size_t i = 0; i < pImmediateCtxs.size(); ++i)
        {
            pImmediateCtxs[i]->WaitForIdle();
            CheckReadback(pImmediateCtxs[i], pReadbacks[i], Data[i]);
            pImmediateCtxs[i]->FinishFrame();
        }

        // Return the command buffers to the pools, so that the next iteration reuses them
        pDevice->ReleaseStaleResources();
    }
}

// Command lists must stay valid after the application has released the deferred context that recorded them.
class CommandListLifetimeTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        GPUTestingEnvironment* pEnv = GPUTestingEnvironment::GetInstance();
        if (pEnv->GetNumDeferredContexts() == 0)
            GTEST_SKIP() << "Deferred contexts are not supported by this device";

        m_pDevice  = pEnv->GetDevice();
        m_pContext = pEnv->GetDeviceContext();

        CreateCopyBuffers(m_pDevice, sizeof(CopyTestData), Uint64{1} << m_pContext->GetDesc().ContextId, &m_pSource, &m_pReadback);
        ASSERT_NE(m_pSource, nullptr);
        ASSERT_NE(m_pReadback, nullptr);

        // The test must own the only reference to the context
        m_pDevice->CreateDeferredContext(&m_pDeferredCtx);
        ASSERT_NE(m_pDeferredCtx, nullptr);
        m_wpDeferredCtx = m_pDeferredCtx;
        m_pDeferredCtx->Begin(m_pContext->GetDesc().ContextId);
    }

    void TearDown() override
    {
        if (m_pDevice != nullptr)
            GPUTestingEnvironment::GetInstance()->Reset();
    }

    void FinishCommandList()
    {
        m_pDeferredCtx->FinishCommandList(&m_pCmdList);
        ASSERT_NE(m_pCmdList, nullptr);
    }

    void ExecuteCommandList()
    {
        ICommandList* pCmdList = m_pCmdList;
        m_pContext->ExecuteCommandLists(1, &pCmdList);
    }

    bool IsDeferredContextAlive()
    {
        return m_wpDeferredCtx.Lock() != nullptr;
    }

    void CheckResult()
    {
        m_pContext->WaitForIdle();
        CheckReadback(m_pContext, m_pReadback, m_Data);
    }

    const CopyTestData m_Data = GetCopyTestData(1024);

    IRenderDevice*  m_pDevice  = nullptr;
    IDeviceContext* m_pContext = nullptr;

    RefCntAutoPtr<IBuffer>        m_pSource;
    RefCntAutoPtr<IBuffer>        m_pReadback;
    RefCntAutoPtr<IDeviceContext> m_pDeferredCtx;
    RefCntWeakPtr<IDeviceContext> m_wpDeferredCtx;
    RefCntAutoPtr<ICommandList>   m_pCmdList;
};

TEST_F(CommandListLifetimeTest, ReleaseContextBeforeExecution)
{
    RecordCopy(m_pDeferredCtx, m_pSource, m_pReadback, m_Data);
    FinishCommandList();

    m_pDeferredCtx.Release();
    ExecuteCommandList();
    EXPECT_FALSE(IsDeferredContextAlive());

    CheckResult();
    m_pCmdList.Release();
}

TEST_F(CommandListLifetimeTest, ReleaseContextAfterExecution)
{
    RecordCopy(m_pDeferredCtx, m_pSource, m_pReadback, m_Data);
    FinishCommandList();

    ExecuteCommandList();
    m_pDeferredCtx->FinishFrame();
    m_pDeferredCtx.Release();
    EXPECT_FALSE(IsDeferredContextAlive());

    m_pCmdList.Release();
    CheckResult();
}

TEST_F(CommandListLifetimeTest, ReleaseContextWithoutExecution)
{
    if (m_pDevice->GetDeviceInfo().IsVulkanDevice())
        GTEST_SKIP() << "All command lists must be executed in Vulkan";

    m_pDeferredCtx->CopyBuffer(m_pSource, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
                               m_pReadback, 0, sizeof(CopyTestData), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    FinishCommandList();

    m_pDeferredCtx.Release();
    m_pCmdList.Release();
    EXPECT_FALSE(IsDeferredContextAlive());
}

} // namespace
