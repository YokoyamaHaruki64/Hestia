# Graphicsの型

[処理・構造](README.md)

## Systemと資源管理

| 型 | 責務 | 定義 |
| --- | --- | --- |
| `GraphicsSystem` | Backendの所有、描画提出、View/Projection設定、Asset Uploadの入口 | [GraphicsSystem.h](../../../Engine/Include/Graphics/GraphicsSystem.h) |
| `DX12Backend` | DX12資源・コマンド記録・同期・Presentを管理 | [DX12Backend.h](../../../Engine/Include/Graphics/DX12Backend.h) |
| `FrameContext` | フレームごとのallocator、command list、Frame定数Buffer、Uploadページ、Materialのバインドキャッシュ、shader-visible SRV heapとFence値 | [DX12Frames.h](../../../Engine/Include/Graphics/DX12Frames.h) |
| `WaitingResource` | 転送用ResourceのComPtrと解放可能になるFence値 | 同上 |
| 転送の記録先（`DX12Resources`） | 1つのCommandListとフレーム数分のAllocator。1フレーム分の転送を記録し、`SubmitUploads`で1回の送信にまとめる | 同上 |
| `UploadContext` | allocator、command list、使用中Fence値、空き状態 | 同上、Pool内部 |
| `RootParameterIndex` | Frame/Object/Material CBV、System/Material SRVのRoot引数番号 | 同上 |
| `DrawDataPage` | Object定数・Material定数・インスタンスデータのUpload用Resourceとmap先 | [DX12Frames.h](../../../Engine/Include/Graphics/DX12Frames.h) |
| `MaterialBinding` | フレーム内で共有するMaterial定数のGPUアドレスとSRVテーブル先頭 | 同上 |
| `GPUResourceStorage<TAsset,TGpuResource>` | HandleとGPU Resourceの対応を所有。Registerで重複indexを拒否、Getで世代も照合、Clearで全解放 | [GPUResourceStorage.h](../../../Engine/Include/Graphics/GPUResourceStorage.h) |
| `GPUResourceStorage::Slot` | Resourceとgenerationを保持する内部slot | 同上 |

## 描画データ

以下のC++型は、スレッドをまたぐ提出の型が [RenderSubmission.h](../../../Engine/Include/Graphics/RenderSubmission.h)、GPUの型が [DX12Types.h](../../../Engine/Include/Graphics/DX12Types.h) に定義される。ComPtrはCOM参照を所有する。descriptor indexはBackend所有heap内の位置であり、それ単独ではheapを所有しない。

| 型 | 保持するデータ・意味 |
| --- | --- |
| `DXRenderTexture` | Resource、RTV index、SRV index。描画先の組 |
| `DXDepthStencil` | Resource、DSV、depth/stencilそれぞれのSRV index |
| `DXTexture` | Texture Resourceとmaster SRV index。CPU Textureに対応 |
| `DXVertexBuffer` | ResourceとD3D12_VERTEX_BUFFER_VIEW |
| `DXMesh` | Stream別Vertex Buffer、index Resource/view、頂点数、SubMeshの描画範囲 |
| `PerFrameConstants` | View、Projection、cameraPosition、経過時間 |
| `PerObjectConstants` | worldMatrix |
| `RenderData` | worldMatrix、Meshの非所有ポインタ、MaterialSlot順のMaterialの非所有ポインタ列、インスタンス色 |

## HLSLの型

`Common.hlsl` の `PSInput_Default` はclip位置・world位置・UV・法線・接線・色、`PSInput_Sprite` はclip位置・UV・色を持つ。`Sprite.matsh` は位置・UV・色を持つ `SpriteInput` を定義し、VSからPSへ `PSInput_Sprite` を渡す。

`Common.hlsl` の `PerFrameBuffer` と `PerObjectBuffer` はC++側のFrame定数とObject定数に対応する。Materialの数値PropertyにはCompilerが生成する `PerMaterial` CBufferを使う。 [MaterialShaderの実装仕様](MaterialShader.md)
