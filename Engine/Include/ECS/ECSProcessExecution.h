/*=============================================================================

 File   : ECSProcessExecution.h
 Desc   : Process関数型のTraitsと共通呼び出し入口を定義する。

------------------------------------------------------------------------------

 Date   : 2026/10/16
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _ECS_PROCESS_EXECUTION_H_
#define _ECS_PROCESS_EXECUTION_H_

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "ECS/Chunk.h"
#include "Log/Logger.h"

namespace Hestia
{

    /// @brief Engineから指定されるProcess実行phase
    enum class ECSProcessPhase
    {
        FrameBegin,
        Update,
        LateUpdate,
        PreRender,
        FixedUpdate,
    };

    /// @brief Chunk内のComponent列を借用する
    template<class T>
    class ComponentColumn
    {
    public:
        explicit ComponentColumn(T* data) noexcept : m_data(data) {}

        /// @brief 指定行のComponentを取得する
        T& operator[](size_t row) const noexcept { return m_data[row]; }

        /// @brief Chunk内で連続する列の先頭を取得する
        T* Data() const noexcept { return m_data; }

    private:
        T* m_data;  // 非所有。Chunk内の列の先頭で、構造変更まで有効
    };

    template<class T>
    using Read = ComponentColumn<const T>;

    template<class T>
    using Write = ComponentColumn<T>;

    /// @brief 実行に必要なComponent。列の借用は行わない
    template<class T>
    struct With {};

    /// @brief 実行対象から除くComponent
    template<class T>
    struct Without {};

    /// @brief Processに所属するComponent型の一覧
    template<class... Ts>
    struct ComponentList {};

    enum class ECSComponentAccess
    {
        Read,
        Write,
        With,
        Without,
    };

    struct ECSProcessComponent
    {
        ComponentTypeId type;
        ECSComponentAccess access;
    };

    /// @brief 並列のProcessで、呼び出しを受け持つジョブを表す
    struct ECSJobContext
    {
        std::uint32_t index = 0;    // ジョブの番号。0～count - 1
        std::uint32_t count = 1;    // ジョブ数。直列で呼ぶときは{0, 1}
    };

    /// @brief 共通入口へ渡すChunk 1つ分の呼び出し
    struct ECSChunkCall
    {
        Chunk& chunk;
        std::span<const size_t> columns;    // そのChunkのArchetypeでのRun引数順の列番号
        ECSJobContext job;
    };

    /// @brief ProcessをChunk単位で呼び出す共通入口
    using ECSProcessInvoke = void (*)(const ECSChunkCall&);

    /// @brief 並列実行の登録設定。grainが0なら直列
    struct ECSProcessParallel
    {
        std::uint32_t grain = 0;                            // 1ジョブあたりのChunk数
        void (*beginJobs)(std::uint32_t jobCount) = nullptr;// 任意。ジョブの前にMainで呼ぶ
        void (*endJobs)() = nullptr;                        // 任意。全ジョブの後にMainで呼ぶ
    };

    namespace ECSDetail
    {
        // Run引数型からComponent型・アクセス種別・列の解決方法を引く
        template<class Argument>
        struct QueryArgument;

        template<class T>
        struct QueryArgument<ComponentColumn<T>>
        {
            using Component = std::remove_const_t<T>;
            static constexpr ECSComponentAccess ACCESS = std::is_const_v<T>
                ? ECSComponentAccess::Read : ECSComponentAccess::Write;
            static constexpr bool USES_COLUMN = true;

            static ComponentColumn<T> Resolve(Chunk& chunk, size_t column) noexcept
            {
                return ComponentColumn<T>(static_cast<T*>(chunk.GetElement(column, 0)));
            }
        };

        template<class T>
        struct QueryArgument<With<T>>
        {
            using Component = T;
            static constexpr ECSComponentAccess ACCESS = ECSComponentAccess::With;
            static constexpr bool USES_COLUMN = false;

            static With<T> Resolve(Chunk&, size_t) noexcept { return {}; }
        };

        template<class T>
        struct QueryArgument<Without<T>>
        {
            using Component = T;
            static constexpr ECSComponentAccess ACCESS = ECSComponentAccess::Without;
            static constexpr bool USES_COLUMN = false;

            static Without<T> Resolve(Chunk&, size_t) noexcept { return {}; }
        };

        template<class T>
        concept QueryParameter = requires { typename QueryArgument<T>::Component; };

        // Process::Componentsがあればその型、なければvoidを所属指定として返す
        template<class Process, class = void>
        struct ProcessComponents
        {
            using Type = void;
        };

        template<class Process>
        struct ProcessComponents<Process, std::void_t<typename Process::Components>>
        {
            using Type = typename Process::Components;
        };

        // Runの形ごとの特殊化が共有する本体。PassJobならentitiesの直後にECSJobContextを渡す
        template<bool PassJob, class... Args>
        struct ProcessFunctionTraits
        {
            /// @note Inactiveや破棄予約中を含む全行を渡す
            template<auto Function>
            static void Invoke(const ECSChunkCall& call)
            {
                assert(call.columns.size() == sizeof...(Args));
                InvokeImpl<Function>(call, std::index_sequence_for<Args...>{});
            }

            /// @brief Runの引数順にComponentの実行条件を取得する
            /// @return 未登録型、重複、またはTag列の要求があれば空
            static std::optional<std::vector<ECSProcessComponent>> BuildRequirements(
                const ComponentRegistry& registry)
            {
                std::vector<ECSProcessComponent> result;
                result.reserve(sizeof...(Args));
                if (!(AppendRequirement<Args>(registry, result) && ...))
                    return std::nullopt;

                return result;
            }

        private:
            // 1引数分の実行条件を検証して追加する
            template<class Arg>
            static bool AppendRequirement(const ComponentRegistry& registry,
                std::vector<ECSProcessComponent>& requirements)
            {
                using Argument = QueryArgument<Arg>;
                const auto id = registry.GetId<typename Argument::Component>();
                if (!id || (Argument::USES_COLUMN && registry.GetInfo(*id)->size == 0))
                {
                    Logger::Error("ECS Process requires an unregistered Component or a Tag column");
                    return false;
                }

                // WithとWithoutの矛盾も、同一型への重複要求として拒否する
                if (std::ranges::find(requirements, *id, &ECSProcessComponent::type) != requirements.end())
                {
                    Logger::Error("ECS Process has a duplicate Component requirement");
                    return false;
                }

                requirements.push_back({ *id, Argument::ACCESS });
                return true;
            }

            // 各引数を列番号から解決し、Chunkの全行を一度にFunctionへ渡す
            template<auto Function, size_t... Indices>
            static void InvokeImpl(const ECSChunkCall& call, std::index_sequence<Indices...>)
            {
                const std::span<const Entity> entities = call.chunk.GetEntities();
                if constexpr (PassJob)
                    Function(entities.size(), entities.data(), call.job,
                        QueryArgument<Args>::Resolve(call.chunk, call.columns[Indices])...);
                else
                    Function(entities.size(), entities.data(),
                        QueryArgument<Args>::Resolve(call.chunk, call.columns[Indices])...);
            }
        };
    }

    /// @brief RunのRead / Write / With / WithoutをChunk単位の呼び出しに接続する
    template<class FunctionType>
    struct ECSProcessFunctionTraits;

    template<ECSDetail::QueryParameter... Args>
    struct ECSProcessFunctionTraits<void (*)(size_t, const Entity*, Args...)>
        : ECSDetail::ProcessFunctionTraits<false, Args...>
    {
    };

    template<ECSDetail::QueryParameter... Args>
    struct ECSProcessFunctionTraits<void (*)(size_t, const Entity*, Args...) noexcept>
        : ECSDetail::ProcessFunctionTraits<false, Args...>
    {
    };

    // ジョブの番号を受け取るRun。ECSJobContextはComponentの条件に含めない
    template<ECSDetail::QueryParameter... Args>
    struct ECSProcessFunctionTraits<void (*)(size_t, const Entity*, ECSJobContext, Args...)>
        : ECSDetail::ProcessFunctionTraits<true, Args...>
    {
    };

    template<ECSDetail::QueryParameter... Args>
    struct ECSProcessFunctionTraits<void (*)(size_t, const Entity*, ECSJobContext, Args...) noexcept>
        : ECSDetail::ProcessFunctionTraits<true, Args...>
    {
    };

    /// @brief WorldがFunctionの重複登録を判定するための共通入口
    template<auto Function>
    inline constexpr ECSProcessInvoke ProcessKey =
        &ECSProcessFunctionTraits<decltype(Function)>::template Invoke<Function>;
}

#endif // _ECS_PROCESS_EXECUTION_H_
