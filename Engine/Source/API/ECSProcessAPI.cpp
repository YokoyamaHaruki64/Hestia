/*=============================================================================

 File   : ECSProcessAPI.cpp
 Desc   : 公開 Process の操作テーブルの一覧を作る。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/ECSProcessAPI.h"

namespace Hestia
{
    ECSProcessAPI CreateECSProcessAPI() noexcept
    {
        return {
            .meshRenderer = { .api = CreateMeshRendererAPI() },
            .transform = { .api = CreateTransformAPI() },
            .volume = { .api = CreateVolumeAPI() },
        };
    }
}
