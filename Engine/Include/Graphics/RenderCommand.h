/*=============================================================================

 File   : RenderCommand.h
 Desc   : メインスレッドからレンダースレッドへ積む描画コマンド群を定義する。

------------------------------------------------------------------------------

 Date   : 2026/12/14
 Author : Yokoyama Haruki

=============================================================================*/

#ifndef _RENDER_COMMAND_H_
#define _RENDER_COMMAND_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#include "Asset/AssetData.h"
#include "Graphics/DX12Backend.h"
#include "Graphics/DX12Types.h"
#include "Log/Logger.h"

namespace Hestia
{
    class RenderTarget;

    /// @brief 同じカテゴリ内では投入順を維持する
    enum class RenderCommandOrder : std::uint8_t
    {
        ResourceUpload = 0,
        MaterialSync = 1,
        WorldMutation = 2,
        Presentation = 3,
    };

    /// @brief レンダースレッドがフレーム先頭で消化する非同期コマンドの基底
    class IRenderCommand
    {
    public:
        virtual ~IRenderCommand() = default;
        virtual RenderCommandOrder GetOrder() const = 0;
        virtual void Execute(DX12Backend& backend) = 0;
    };

    /// @brief CPU Mesh を GPU バッファへ登録するコマンド
    class UploadMeshCommand final : public IRenderCommand
    {
    public:
        UploadMeshCommand(AssetHandle<Mesh> handle, const Mesh* mesh)
            : m_handle(handle), m_mesh(mesh)
        {
        }

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::ResourceUpload; }

        void Execute(DX12Backend& backend) override
        {
            if (m_mesh && !backend.UploadMesh(m_handle, *m_mesh))
                Logger::Error("Mesh GPU upload failed on render thread");
        }

    private:
        AssetHandle<Mesh> m_handle;
        const Mesh* m_mesh = nullptr;                   // AssetSystem から借用した CPU Mesh。消化まで有効である前提
    };

    /// @brief 画素バッファ所有権ごと Texture を GPU へ登録するコマンド
    class UploadTextureCommand final : public IRenderCommand
    {
    public:
        UploadTextureCommand(
            AssetHandle<Texture> handle,
            const TextureDesc& desc,
            const void* pixels,
            std::size_t rowPitch,
            std::size_t slicePitch,
            std::shared_ptr<const void> pixelOwner)
            : m_handle(handle)
            , m_desc(desc)
            , m_pixels(pixels)
            , m_rowPitch(rowPitch)
            , m_slicePitch(slicePitch)
            , m_pixelOwner(std::move(pixelOwner))
        {
        }

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::ResourceUpload; }

        void Execute(DX12Backend& backend) override
        {
            if (!backend.UploadTexture(m_handle, m_desc, m_pixels, m_rowPitch, m_slicePitch))
                Logger::Error("Texture GPU upload failed on render thread");
        }

    private:
        AssetHandle<Texture> m_handle;
        TextureDesc m_desc;
        const void* m_pixels = nullptr;                 // m_pixelOwner が寿命を保証する画素
        std::size_t m_rowPitch = 0;
        std::size_t m_slicePitch = 0;
        std::shared_ptr<const void> m_pixelOwner;       // 消化まで画素を保持する所有者
    };

    /// @brief Material の定数バッファと Texture 参照を DXMaterial へ同期するコマンド
    class SyncMaterialCommand final : public IRenderCommand
    {
    public:
        explicit SyncMaterialCommand(MaterialSyncData data)
            : m_data(std::move(data))
        {
        }

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::MaterialSync; }

        void Execute(DX12Backend& backend) override
        {
            backend.SyncMaterial(m_data);
        }

    private:
        MaterialSyncData m_data;
    };

    /// @brief 未設定の Slot に使う代替 Material を設定し、その定数を同期するコマンド
    class SetMissingMaterialCommand final : public IRenderCommand
    {
    public:
        SetMissingMaterialCommand(const Material* material, MaterialSyncData data)
            : m_material(material), m_data(std::move(data))
        {
        }

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::MaterialSync; }

        void Execute(DX12Backend& backend) override
        {
            backend.SetMissingMaterial(m_material);
            backend.SyncMaterial(m_data);
        }

    private:
        const Material* m_material = nullptr;           // AssetSystem から借用。Finalize まで有効
        MaterialSyncData m_data;
    };

    /// @brief 読み込んだ .scrsh の PSO を作るコマンド
    class RegisterScreenEffectCommand final : public IRenderCommand
    {
    public:
        explicit RegisterScreenEffectCommand(const ScreenEffect& effect) : m_effect(effect) {}

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::ResourceUpload; }
        void Execute(DX12Backend& backend) override { backend.RegisterScreenEffect(m_effect); }

    private:
        const ScreenEffect& m_effect;                   // AssetSystem から借用
    };

    /// @brief .litsh の PSO を作り、値を置き換えるコマンド
    class SyncShadingModelCommand final : public IRenderCommand
    {
    public:
        SyncShadingModelCommand(const LightingShader& shader, PackedProperties properties)
            : m_shader(shader), m_properties(std::move(properties))
        {
        }

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::MaterialSync; }
        void Execute(DX12Backend& backend) override { backend.SyncShadingModel(m_shader, std::move(m_properties)); }

    private:
        const LightingShader& m_shader;                 // AssetSystem から借用
        PackedProperties m_properties;
    };

    /// @brief 1 フレーム分の Static の変化をまとめて永続描画列へ反映する
    class SyncStaticRenderablesCommand final : public IRenderCommand
    {
    public:
        explicit SyncStaticRenderablesCommand(StaticRenderableChanges changes) : m_changes(std::move(changes)) {}

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::WorldMutation; }
        void Execute(DX12Backend& backend) override { backend.SyncStatic(m_changes); }

    private:
        StaticRenderableChanges m_changes;
    };
    /// @brief RenderTarget に対応する GPU 描画先をリサイズするコマンド
    class ResizeRenderTargetCommand final : public IRenderCommand
    {
    public:
        ResizeRenderTargetCommand(const RenderTarget* target, int width, int height)
            : m_target(target), m_width(width), m_height(height)
        {
        }

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::Presentation; }

        void Execute(DX12Backend& backend) override
        {
            backend.ResizeRenderTarget(m_target, m_width, m_height);
        }

    private:
        const RenderTarget* m_target = nullptr;         // メインスレッド所有の描画先。GPU 描画先の検索キー
        int m_width = 0;
        int m_height = 0;
    };

    /// @brief SwapChain BackBuffer の寸法を変更するコマンド
    class ResizeBackBufferCommand final : public IRenderCommand
    {
    public:
        ResizeBackBufferCommand(int width, int height)
            : m_width(width), m_height(height)
        {
        }

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::Presentation; }

        void Execute(DX12Backend& backend) override
        {
            backend.ResizeBackBuffer(m_width, m_height);
        }

    private:
        int m_width = 0;
        int m_height = 0;
    };

    /// @brief BackBuffer へコピーする出力先 RenderTarget を設定するコマンド
    class SetPresentTargetCommand final : public IRenderCommand
    {
    public:
        explicit SetPresentTargetCommand(const RenderTarget* target)
            : m_target(target)
        {
        }

        RenderCommandOrder GetOrder() const override { return RenderCommandOrder::Presentation; }

        void Execute(DX12Backend& backend) override
        {
            backend.SetPresentTarget(m_target);
        }

    private:
        const RenderTarget* m_target = nullptr;         // メインスレッド所有の描画先。null は BackBuffer へコピーしない
    };
}

#endif // _RENDER_COMMAND_H_
