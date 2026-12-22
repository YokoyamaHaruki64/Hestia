/*=============================================================================

 File   : ECSProcess.h
 Desc   : Component条件と対象ChunkへのProcess呼び出し情報を保持する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ECS_PROCESS_H_
#define _ECS_PROCESS_H_

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "Profiler/Profiler.h"
#include <vector>

#include "ECS/ECSProcessExecution.h"
#include "Log/Logger.h"

namespace Hestia
{
    class Archetype;

    // @brief Archetypeと要求ComponentのArchetype内の列。要求順に格納される。
    struct ECSProcessArchetype
    {
        Archetype* archetype = nullptr;     // 非所有。Worldが所有する
        std::vector<size_t> columnIndices;  // With・Withoutの引数は列を持たないため0で埋める
    };

    /// @brief ECSのSにおける処理単位。ArchetypeとChunkを横断してProcess関数を呼び出す。
    /// @note ECSProcessはWorldの所有で、ArchetypeはProcessの所有ではない
    class ECSProcess
    {
    public:
        ECSProcess() = default;
        ECSProcess(const ECSProcess&) = delete;
        ECSProcess& operator=(const ECSProcess&) = delete;
        ECSProcess(ECSProcess&&) noexcept = default;
        ECSProcess& operator=(ECSProcess&&) noexcept = default;

        /// @brief 関数型から条件・共通入口を作成する
        /// @return 作成成功時はProcess、要求Componentが未登録または重複する場合は空
        /// @param parallel grainが0なら直列。並列で呼ぶ場合は、Run中にJobSystemが初期化されている
        template<auto Function, class Components = void>
        static std::optional<ECSProcess> Create(const ComponentRegistry& registry,
            ECSProcessPhase phase, [[maybe_unused]] std::string_view name = {},
            const ECSProcessParallel& parallel = {})
        {
#if HESTIA_PROFILE_SCOPES
            const auto* scopeName = Profiler::RegisterScopeName(name);
#endif
            using Traits = ECSProcessFunctionTraits<decltype(Function)>;
            auto requirements = Traits::BuildRequirements(registry);
            if (!requirements)
                return std::nullopt;

            ECSProcess process;
            process.m_phase = phase;
            process.m_parallel = parallel;
#if HESTIA_PROFILE_SCOPES
            process.m_name = scopeName;
#endif
            process.m_requirements = std::move(*requirements);
            process.m_invoke = &Traits::template Invoke<Function>;

            // 所属の指定を省略した場合は列を使うComponentを所属とする
            if constexpr (std::is_void_v<Components>)
            {
                for (const auto& requirement : process.m_requirements)
                {
                    if (requirement.access == ECSComponentAccess::Read ||
                        requirement.access == ECSComponentAccess::Write)
                        process.m_components.push_back(requirement.type);
                }
            }
            else if (!process.SetComponents(registry, Components{}))
                return std::nullopt;

            return process;
        }

#if HESTIA_PROFILE_SCOPES
        /// @brief 計測に使う登録名を取得する
        const char* GetName() const noexcept { return m_name; }
#endif

        /// @brief 登録された実行phaseを取得する。
        ECSProcessPhase GetPhase() const noexcept { return m_phase; }

        /// @brief World検索に使う共通入口を取得する。
        ECSProcessInvoke GetInvoke() const noexcept { return m_invoke; }

        /// @brief 所属するComponent型を取得する
        std::span<const ComponentTypeId> GetComponents() const noexcept { return m_components; }

        /// @brief Runが要求するComponentとアクセス種別を引数順で取得する
        std::span<const ECSProcessComponent> GetRequirements() const noexcept { return m_requirements; }

        /// @brief Runの実行条件をすべて満たすArchetypeならtrue
        bool CanExecute(const Archetype& archetype) const noexcept;

        /// @brief 所属Componentをすべて含むArchetypeならtrue。所属が空の内部Processは常にfalse
        bool IsIncludedIn(const Archetype& archetype) const noexcept;

        /// @brief 実行対象のArchetypeと列対応を登録する
        /// @pre CanExecuteがtrueを返すArchetypeを渡す
        void RegisterArchetype(Archetype& archetype);

        /// @brief 登録済みの空でないChunkを処理する。並列のProcessはChunkを分けてジョブで実行し、終わるまで待つ
        /// @note 並列でもArchetype→Chunkの走査順でジョブの番号を振る。Grain以下の件数は呼び出しスレッドで直列に呼ぶ
        void Run();

    private:
        // 並列のProcessが毎フレーム集める、呼び出し対象のChunk
        struct ChunkTarget
        {
            Chunk* chunk = nullptr;             // 非所有。Worldが所有し、Scene解放まで移動しない
            std::span<const size_t> columns;    // m_archetypesの列対応を借用する
        };

        // 並列のProcessの実行。ChunkTargetを作り直してからジョブに分ける
        void RunParallel();

        // 明示指定された所属Componentを登録する。未登録・重複があればfalse
        template<class... Ts>
        bool SetComponents(const ComponentRegistry& registry, ComponentList<Ts...>)
        {
            m_components.reserve(sizeof...(Ts));
            const auto append = [this, &registry](auto type)
            {
                const auto id = registry.GetId<typename decltype(type)::type>();
                if (!id || std::ranges::find(m_components, *id) != m_components.end())
                    return false;

                m_components.push_back(*id);
                return true;
            };
            return (append(std::type_identity<Ts>{}) && ...);
        }

#if HESTIA_PROFILE_SCOPES
        const char* m_name = nullptr;   // Profilerが所有する登録名
#endif
        ECSProcessPhase m_phase = ECSProcessPhase::Update;  // 実行タイミング
        std::vector<ECSProcessComponent> m_requirements;    // Run引数順の実行条件。CanExecuteで使う
        std::vector<ComponentTypeId> m_components;          // AddProcess・RemoveProcessで着脱する所属Component
        std::vector<ECSProcessArchetype> m_archetypes;      // Processが実行対象とするArchetypeと列対応のキャッシュ
        std::vector<ChunkTarget> m_chunkTargets;            // 並列のProcessだけが使う。毎フレーム作り直し、容量は残す
        ECSProcessParallel m_parallel;                      // grainが0なら直列
        ECSProcessInvoke m_invoke = nullptr;                // 実行関数の共通入口
    };

}

#endif // _ECS_PROCESS_H_
