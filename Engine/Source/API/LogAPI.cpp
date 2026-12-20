/*=============================================================================

 File   : LogAPI.cpp
 Desc   : Game の記録要求と呼び出し位置を Engine の Logger へ渡すテーブルを作る。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#include "pch.h"
#include "API/LogAPI.h"
#include "Log/Logger.h"

namespace Hestia
{
    LogAPI CreateLogAPI() noexcept
    {
        return { &Logger::Log, &Logger::Warning, &Logger::Error };
    }
}
