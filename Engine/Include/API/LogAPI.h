/*=============================================================================

 File   : LogAPI.h
 Desc   : Game にログ記録だけを公開する DLL 境界 API を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/08
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _LOG_API_H_
#define _LOG_API_H_

#include <source_location>
#include <string_view>

namespace Hestia
{
    /// @brief Logger の static 記録窓口へ委譲する Game 向けのテーブル。Fatal は公開しない
    struct LogAPI
    {
        /// @brief Logger::Log へ本文と位置をそのまま渡す。
        /// @param message UTF-8 の本文。
        /// @param source Game の呼び出し元で取得した位置。
        void (*Log)(std::string_view message, const std::source_location& source) = nullptr;

        /// @brief Logger::Warning へ本文と位置をそのまま渡す。
        void (*Warning)(std::string_view message, const std::source_location& source) = nullptr;

        /// @brief Logger::Error へ本文と位置をそのまま渡す。
        void (*Error)(std::string_view message, const std::source_location& source) = nullptr;
    };

#if defined(HESTIA_ENGINE_INTERNAL)
    /// @brief Engine.dll 内の Logger に結び付けたテーブルを作る
    LogAPI CreateLogAPI() noexcept;
#endif
}

#endif // _LOG_API_H_
