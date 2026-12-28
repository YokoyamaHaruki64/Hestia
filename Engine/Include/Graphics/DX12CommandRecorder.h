/*=============================================================================

 File   : DX12CommandRecorder.h
 Desc   : 借りた CommandList へ、描画に要る接続と命令を記録する。

------------------------------------------------------------------------------

 Date   : 2026/12/28
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _DX12_COMMAND_RECORDER_H_
#define _DX12_COMMAND_RECORDER_H_

#include "Graphics/DX12Types.h"
#include <cstddef>
#include <span>

namespace Hestia
{
    class DX12Frames;
    class DX12Resources;
    struct DrawCommand;
    struct InstanceLayout;
    enum class PrimitiveTopologyType;

    /// @brief Upload 領域から切り出した、CPU の書き込み先と GPU が読むアドレス
    struct UploadAllocation
    {
        std::byte* mapped = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS address = 0;
    };

    /// @brief 記録範囲 1 つ分の記録先。プールから借りた CommandList と、Upload 領域の切り出し元を持つ
    /// @note 1 つの記録器は 1 つのスレッドだけが使う。DX12Frames::BeginRecord で作り、同じフレームの中で Close する
    class DX12CommandRecorder
    {
    public:
        ID3D12GraphicsCommandList* GetCommandList() const { return m_commandList; }
        DX12Frames& GetFrames() const { return *m_frames; }

        /// @brief 描画が読むカメラ定数、ライト定数、テクスチャの番号の表を接続する
        void BindView(D3D12_GPU_VIRTUAL_ADDRESS camera, D3D12_GPU_VIRTUAL_ADDRESS light,
            D3D12_GPU_VIRTUAL_ADDRESS textures);
        /// @brief BindView と同じものを、CS が読めるように接続する
        void BindComputeView(D3D12_GPU_VIRTUAL_ADDRESS camera, D3D12_GPU_VIRTUAL_ADDRESS light,
            D3D12_GPU_VIRTUAL_ADDRESS textures);
        /// @brief カメラ定数だけを差し替える
        void BindCamera(D3D12_GPU_VIRTUAL_ADDRESS address);

        /// @brief Frame Setup で転送済みの Material 定数を Root CBV に接続する
        /// @return 成功: true / 未転送または転送に失敗: false
        bool BindMaterial(const DXMaterial& material);

        /// @brief バッチのインスタンスを Shader のストライドで連続転送する
        /// @pre 全件が DX12Frames の Upload ページ 1 つに収まる
        void BindInstances(const InstanceLayout& layout, std::span<const DrawCommand> commands,
            std::span<const RenderItem> items);

        /// @brief 同じ並びで前フレームの World 行列を転送する。GBuffer の Pass だけが使う
        void BindPreviousWorlds(std::span<const DrawCommand> commands, std::span<const RenderItem> items);

        /// @brief Shader の要求 Stream を接続して解決済み SubMesh を描画する
        void DrawMesh(const DX12Resources& resources, const DXMesh& mesh, const SubMesh& range,
            PrimitiveTopologyType topology, std::span<const VertexStream> streams, UINT instanceCount);

        /// @brief 記録を閉じ、提出順に並べる CommandList を返す。D3D12 の失敗は Fatal
        ID3D12CommandList* Close();

        /// @brief Shader Pass のトポロジ種別を IA に設定するリスト形式へ変換する
        static D3D_PRIMITIVE_TOPOLOGY ToPrimitiveTopology(PrimitiveTopologyType topology);

    private:
        friend class DX12Frames;

        DX12CommandRecorder(DX12Frames& frames, ID3D12GraphicsCommandList* commandList)
            : m_frames(&frames), m_commandList(commandList) {}

        // 予約済みのブロックから 256 バイト境界の領域を切り出す。足りなければブロックを予約し直す
        UploadAllocation Allocate(std::size_t byteSize);

        DX12Frames* m_frames;
        ID3D12GraphicsCommandList* m_commandList;       // 非所有。DX12Frames のプールが所有する
        UploadAllocation m_block;                       // 予約済みブロックの未使用部分の先頭
        std::size_t m_blockRemaining = 0;
    };
}

#endif // _DX12_COMMAND_RECORDER_H_
