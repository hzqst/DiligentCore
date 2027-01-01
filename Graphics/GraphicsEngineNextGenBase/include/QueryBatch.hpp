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

#pragma once

/// \file
/// Declaration of Diligent::QueryBatch class

#include <mutex>
#include <utility>
#include <vector>

#include "BasicTypes.h"
#include "DebugUtilities.hpp"
#include "Query.h"

namespace Diligent
{

/// Keeps queries that are used by one command buffer and have been discarded before it was submitted.

/// The command buffer may be submitted long after the queries have been discarded if it was recorded by
/// a deferred context. The batch is shared by the context or the command list that owns the command buffer
/// and by the queries.
///
/// The query manager must define DiscardQuery(QUERY_TYPE Type, Uint32 Index, Uint64 FenceValue), where
/// FenceValue is the value that is signaled when all commands that use the query are completed.
template <typename QueryManagerType>
class QueryBatch
{
public:
    explicit QueryBatch(QueryManagerType& QueryMgr) noexcept :
        m_QueryMgr{QueryMgr}
    {}

    ~QueryBatch()
    {
        // If the command buffer has not been submitted, it never will be, so the queries are not in use
        ReturnDiscardedQueries(0);
    }

    // clang-format off
    QueryBatch           (const QueryBatch&)  = delete;
    QueryBatch           (      QueryBatch&&) = delete;
    QueryBatch& operator=(const QueryBatch&)  = delete;
    QueryBatch& operator=(      QueryBatch&&) = delete;
    // clang-format on

    void DiscardQuery(QUERY_TYPE Type, Uint32 Index)
    {
        std::lock_guard<std::mutex> Lock{m_Mtx};
        if (m_IsSubmitted)
            m_QueryMgr.DiscardQuery(Type, Index, m_FenceValue);
        else
            m_DiscardedQueries.emplace_back(Type, Index);
    }

    /// Must be called after the command buffer has been submitted.
    void OnSubmitted(Uint64 FenceValue)
    {
        std::lock_guard<std::mutex> Lock{m_Mtx};
        VERIFY(!m_IsSubmitted, "The command buffer has already been submitted");
        m_IsSubmitted = true;
        m_FenceValue  = FenceValue;
        ReturnDiscardedQueries(FenceValue);
    }

private:
    void ReturnDiscardedQueries(Uint64 FenceValue)
    {
        for (const std::pair<QUERY_TYPE, Uint32>& Query : m_DiscardedQueries)
            m_QueryMgr.DiscardQuery(Query.first, Query.second, FenceValue);
        m_DiscardedQueries.clear();
    }

    QueryManagerType& m_QueryMgr;

    std::mutex m_Mtx;
    bool       m_IsSubmitted = false;
    Uint64     m_FenceValue  = 0;

    std::vector<std::pair<QUERY_TYPE, Uint32>> m_DiscardedQueries;
};

} // namespace Diligent
