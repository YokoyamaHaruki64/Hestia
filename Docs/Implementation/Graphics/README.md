# Graphicsのコードの案内

[全体索引](../README.md) / [描画の全体設計](../../Design/Graphics/HybridPipeline.md)

描画の処理が、どのファイルにあるかをまとめる。処理の内容と契約は設計書に定め、ここには書かない。型ごとの使い方は、各ヘッダーのコメントを参照する。

## 1フレームの流れ

| 段階 | ファイル | 設計 |
| --- | --- | --- |
| 描画の提出。ECSが変わった物体を書き、メインスレッドがビューとUIを積む | [MeshRendererProcess](../../../Engine/Source/ECSProcess/Rendering/MeshRendererProcess.cpp)、[StaticRenderSync](../../../Engine/Source/ECSProcess/Rendering/StaticRenderSync.cpp)、[RenderObjects](../../../Engine/Include/Graphics/RenderObjects.h)、[RenderSubmission](../../../Engine/Include/Graphics/RenderSubmission.h)、[GraphicsSystem](../../../Engine/Source/Graphics/GraphicsSystem.cpp) | [RenderWorld](../../Design/Graphics/RenderWorld.md) |
| レンダースレッドへの命令。AssetとStaticの変更を渡す | [RenderCommand](../../../Engine/Include/Graphics/RenderCommand.h) | [RenderThread](../../Design/Graphics/RenderThread.md) |
| フレーム全体の進行 | [DX12Backend](../../../Engine/Source/Graphics/DX12Backend.cpp) | [RenderThread](../../Design/Graphics/RenderThread.md) |
| 可視判定 | [RenderWorld](../../../Engine/Source/Graphics/RenderWorld.cpp)、[BoundsSoA](../../../Engine/Source/Graphics/BoundsSoA.cpp) | [RenderWorld](../../Design/Graphics/RenderWorld.md) |
| Passの並びと、テクスチャの割り当て・バリア | [RenderPipeline](../../../Engine/Source/Graphics/RenderPipeline.cpp)、[RenderGraph](../../../Engine/Source/Graphics/RenderGraph.cpp)、[ViewTextures](../../../Engine/Source/Graphics/ViewTextures.cpp)、[TextureCatalog](../../../Engine/Source/Graphics/TextureCatalog.cpp) | [RenderGraph](../../Design/Graphics/RenderGraph.md) |
| CommandListの記録 | [RenderPassUtility](../../../Engine/Source/Graphics/RenderPassUtility.cpp)、[DX12CommandRecorder](../../../Engine/Source/Graphics/DX12CommandRecorder.cpp) | [ParallelRender](../../Design/Graphics/ParallelRender.md) |
| 表示 | [DX12Presentation](../../../Engine/Source/Graphics/DX12Presentation.cpp)、[OverlayHook](../../../Engine/Include/Graphics/OverlayHook.h) | [RenderThread](../../Design/Graphics/RenderThread.md) |

## Pass

| Pass | ファイル | 設計 |
| --- | --- | --- |
| 影 | [ShadowPass](../../../Engine/Source/Graphics/ShadowPass.cpp) | [ShadowMap](../../Design/ShadowMap.md) |
| GBuffer | [GBufferPass](../../../Engine/Source/Graphics/GBufferPass.cpp) | [HybridPipeline](../../Design/Graphics/HybridPipeline.md) |
| 光の計算 | [LightingPass](../../../Engine/Source/Graphics/LightingPass.cpp) | [LightingShader](../../Design/Graphics/LightingShader.md) |
| 半透明・Unlit・空 | [ForwardRenderPass](../../../Engine/Source/Graphics/ForwardRenderPass.cpp) | [RenderPass](../../Design/RenderPass.md) |
| SSR・SSGI・Bloom・ToneMapなどの`.scrsh` | [ComputePass](../../../Engine/Source/Graphics/ComputePass.cpp) | [ScreenEffectShader](../../Design/Graphics/ScreenEffectShader.md) |
| ゲーム内UI | [UIRenderPass](../../../Engine/Source/Graphics/UIRenderPass.cpp) | [UI](../../Design/UI/README.md) |

## DX12の資源

| 役割 | ファイル | 設計 |
| --- | --- | --- |
| デバイス、キュー、フェンス | [DX12Device](../../../Engine/Source/Graphics/DX12Device.cpp) | [最低デバイス要件](../../Design/SystemRequirements.md) |
| フレームごとの記録資源と定数領域 | [DX12Frames](../../../Engine/Source/Graphics/DX12Frames.cpp) | [ParallelRender](../../Design/Graphics/ParallelRender.md) |
| Descriptor Heap | [DX12Descriptors](../../../Engine/Source/Graphics/DX12Descriptors.cpp) | [Bindless](../../Design/Graphics/Bindless.md) |
| MeshとTextureの転送、Materialの定数 | [DX12Resources](../../../Engine/Source/Graphics/DX12Resources.cpp) | [RenderThread](../../Design/Graphics/RenderThread.md) |
| Root SignatureとPSO | [DX12Pipelines](../../../Engine/Source/Graphics/DX12Pipelines.cpp)、[DX12MaterialPipeline](../../../Engine/Source/Graphics/DX12MaterialPipeline.cpp) | [RenderPass](../../Design/RenderPass.md) |
| GPU時間の計測 | [DX12GpuTimer](../../../Engine/Source/Graphics/DX12GpuTimer.cpp) | [Profiler](../../Design/Profiler.md) |

## シェーダー

| 役割 | ファイル | 設計 |
| --- | --- | --- |
| `.matsh`・`.litsh`・`.scrsh`に共通の構文の解析と、Propertiesの配置 | [ShaderFile](../../../Engine/Source/Asset/ShaderFile.cpp)、[ShaderLoading](../../../Engine/Source/Asset/ShaderLoading.cpp)、[PropertyLayout](../../../Engine/Source/Asset/PropertyLayout.cpp) | [MaterialShader](../../Design/MaterialShader.md) |
| 種類ごとの読み込み | [MaterialShaderLoader](../../../Engine/Source/Asset/MaterialShaderLoader.cpp)、[LightingShaderLoader](../../../Engine/Source/Asset/LightingShaderLoader.cpp)、[ScreenEffectLoader](../../../Engine/Source/Asset/ScreenEffectLoader.cpp) | [MaterialShader](../../Design/MaterialShader.md)、[LightingShader](../../Design/Graphics/LightingShader.md)、[ScreenEffectShader](../../Design/Graphics/ScreenEffectShader.md) |
| DXCでのコンパイル | [ShaderCompiler](../../../Engine/Source/Graphics/ShaderCompiler.cpp) | [Bindless](../../Design/Graphics/Bindless.md) |
| Propertyの値の保持 | [PropertyValues](../../../Engine/Source/Asset/PropertyValues.cpp)、[Material](../../../Engine/Source/Asset/Material.cpp) | [Materialの保存・読み込み](../../Design/Asset/MaterialSerialization.md) |
| 全シェーダーに共通の宣言。フレーム・カメラの定数、Sampler、Bindless | [Core.hlsl](../../../BuiltinAssets/Shaders/Core.hlsl) | [Bindless](../../Design/Graphics/Bindless.md) |
| `.matsh`用の頂点の変換とインスタンスの取得 | [Common.hlsl](../../../BuiltinAssets/Shaders/Common.hlsl) | [InstancedStruct](../../Design/Graphics/InstancedStruct.md) |
| 光の計算 | [Lighting.hlsl](../../../BuiltinAssets/Shaders/Lighting.hlsl)、[PBR.hlsl](../../../BuiltinAssets/Shaders/PBR.hlsl)、[Shadow.hlsl](../../../BuiltinAssets/Shaders/Shadow.hlsl) | [LightingShader](../../Design/Graphics/LightingShader.md) |
| `.scrsh`用の画面の読み書きと、画面内のレイの追跡 | [Screen.hlsl](../../../BuiltinAssets/Shaders/Screen.hlsl)、[ScreenTrace.hlsl](../../../BuiltinAssets/Shaders/ScreenTrace.hlsl) | [ScreenEffectShader](../../Design/Graphics/ScreenEffectShader.md) |

## Volume

カメラに効く設定は[VolumeProcess](../../../Engine/Source/ECSProcess/Rendering/VolumeProcess.cpp)が1つ選び、ビューと一緒に提出する。 [Volume](../../Design/Graphics/ScreenEffectShader.md#volume)
