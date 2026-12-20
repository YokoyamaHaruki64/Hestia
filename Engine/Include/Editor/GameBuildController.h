/*=============================================================================

 File   : GameBuildController.h
 Desc   : Editor から Game プロジェクトをビルドし、成果物の最新判定と比較を行う。

------------------------------------------------------------------------------

 Date   : 2026/12/20
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _GAME_BUILD_CONTROLLER_H_
#define _GAME_BUILD_CONTROLLER_H_

#include <filesystem>
#include <optional>

#include "Utility/Include/WindowsHeaders.h"

namespace Hestia
{
    /// @brief MSBuild の探索・起動・完了確認と、Game_raw.dll の最新判定・比較を受け持つ
    /// @note ビルドは別プロセスで行い、描画を止めずに完了を確認する。DLL の差し替えとロードは Engine が行う
    class GameBuildController
    {
    public:
        GameBuildController() = default;
        ~GameBuildController() { Finalize(); }

        GameBuildController(const GameBuildController&) = delete;
        GameBuildController& operator=(const GameBuildController&) = delete;

        /// @brief 成果物とプロジェクトのパスを決め、Game プロジェクトがあるか（配布版でないか）を調べる
        void Initialize(const std::filesystem::path& sdkRoot, const std::filesystem::path& gameProjectRoot,
            const std::filesystem::path& executableDirectory);

        /// @brief 実行中のビルドがあれば、完了を待たずにプロセスの借用だけを終える
        void Finalize();

        /// @brief Game プロジェクトを同梱し、Editor からビルドできるか
        bool CanBuild() const noexcept { return m_canBuild; }

        /// @brief ビルドのプロセスが実行中か
        bool IsBuilding() const noexcept { return m_process != nullptr; }

        /// @brief 前回のビルドの記録と照合し、Game_raw.dll が最新か調べる
        /// @return 最新: true / 変更あり・照合の失敗・250 ms 以内に結果が出ない: false（ビルドする側に倒す）
        bool IsCurrent() const;

        /// @brief Editor 構成の Game プロジェクトの増分ビルドを別プロセスで開始する
        /// @return 開始した: true / MSBuild やプロジェクトがない・起動の失敗: false（理由を Error で記録する）
        bool Start();

        /// @brief ビルドの完了を、待たずに確認する
        /// @return 未完了: nullopt / 完了: 成功なら true（失敗は Error でログの場所を記録する）
        std::optional<bool> Poll();

        /// @brief Game_raw.dll と使用中の Game.dll の中身を比較する
        /// @return 差分あり（Game.dll がない場合を含む）: true / 同じ: false / 読み取りの失敗: nullopt
        std::optional<bool> HasDllChanges() const;

    private:
        std::filesystem::path m_sdkRoot;            // GameCodeGenerator の場所
        std::filesystem::path m_gameProjectRoot;    // Game.vcxproj とビルドログの場所
        std::filesystem::path m_executableDirectory; // Game_raw.dll と Game.dll の場所
        bool m_canBuild = false;
        HANDLE m_process = nullptr;                 // 実行中の MSBuild。完了の確認か Finalize で閉じる
    };
}

#endif // _GAME_BUILD_CONTROLLER_H_
