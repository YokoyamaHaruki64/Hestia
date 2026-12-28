/*=============================================================================

 File   : ECSProcessAPI.h
 Desc   : 個別 Process の型付き公開 API と登録済みハンドルを結び付ける。

------------------------------------------------------------------------------

 Date   : 2026/11/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ECS_PROCESS_API_H_
#define _ECS_PROCESS_API_H_

#include <type_traits>

#include "Engine/Include/API/EntityAPI.h"
#include "Engine/Include/API/ECSProcess/MeshRendererAPI.h"
#include "Engine/Include/API/ECSProcess/TransformAPI.h"
#include "Engine/Include/API/ECSProcess/VolumeAPI.h"

namespace Hestia
{
    /// @brief 個別操作テーブルと、追加・検索に使う登録済み Process を保持する。
    template<class API>
    struct ECSProcessBinding
    {
        API api{};                // APIクラス
        ProcessHandle process;    // APIに対応するProcessのハンドル
    };

    /// @brief Game へ公開する Process の操作テーブルの一覧
    /// @note 公開 Process を足すときは、メンバー・Member・CreateECSProcessAPI の3か所に1行ずつ書く。
    /// 書き忘れは Facade の Get<API>() がコンパイルエラーにする
    struct ECSProcessAPI
    {
        ECSProcessBinding<MeshRendererAPI> meshRenderer;
        ECSProcessBinding<TransformAPI> transform;
        ECSProcessBinding<VolumeAPI> volume;

        template<class API>
        ECSProcessBinding<API>& Get() noexcept { return this->*Member(std::type_identity<API>{}); }

        template<class API>
        const ECSProcessBinding<API>& Get() const noexcept { return this->*Member(std::type_identity<API>{}); }

    private:
        static constexpr auto Member(std::type_identity<MeshRendererAPI>) noexcept { return &ECSProcessAPI::meshRenderer; }
        static constexpr auto Member(std::type_identity<TransformAPI>) noexcept { return &ECSProcessAPI::transform; }
        static constexpr auto Member(std::type_identity<VolumeAPI>) noexcept { return &ECSProcessAPI::volume; }
    };

#if defined(HESTIA_ENGINE_INTERNAL)
    /// @brief 各 Process の操作に結び付けたテーブルを作る。Process のハンドルは ECS の登録時に設定する
    ECSProcessAPI CreateECSProcessAPI() noexcept;
#endif
}

#endif // _ECS_PROCESS_API_H_
