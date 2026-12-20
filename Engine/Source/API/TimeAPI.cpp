/*=============================================================================

 File   : TimeAPI.cpp
 Desc   : TimeSystem の時間値と時間倍率の設定を Game へ渡すテーブルを作る。

------------------------------------------------------------------------------

 Date   : 2026/10/07
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/TimeAPI.h"
#include "Time/TimeSystem.h"

namespace Hestia
{
    TimeAPI CreateTimeAPI(const TimeSystem& system) noexcept
    {
        return { &system.GetData(), &TimeSystem::SetTimeScale };
    }
}
