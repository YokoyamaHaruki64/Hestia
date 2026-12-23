# Bindless移行の設計（Phase 2）

## 目的とスコープ

Phase 1（[レンダースレッド分離](RenderThread.md)）に続く**Phase 2**の契約を定める。[最低デバイス要件](../SystemRequirements.md)（Feature Level 12_0・Shader Model 6.6・Resource Binding Tier 3）を前提に、フレームごとのDescriptor複製（`CopyDescriptorsSimple`）と全Descriptor Tableを廃止し、単一Shader-Visible Descriptor Heapからの直接参照へ移行する。

### 後続フェーズへの引き継ぎ（Phase 2スコープ外）

- **Agility SDKの同梱**：開発環境ではOS同梱のD3D12および既存DXC 1.9で動作させ、他環境への配布対応時に同梱を検討する。
- **SRVスロットの再利用と拡張**：FreeListによるスロット再利用は、RenderTexture（動的な描画先）またはAssetのアンロードを導入するときに、それぞれの削除経路と同時に入れる（[Descriptorと描画先の回収](RenderThread.md#descriptorと描画先の回収段階導入)）。ヒープ容量の動的拡張はさらに後続で検討する。画面の大きさで作るテクスチャは、FreeListを待たずに、ビューごとに決まった番号へ上書きする（[RenderGraphのテクスチャの表](RenderGraph.md#ビューのテクスチャの表)）。Root Signatureへの追加は[Hybrid Pipeline](HybridPipeline.md#シェーダーのレジスタとroot-signature)に定める。
- **Material定数のGPU常駐化**：`PerMaterial`定数バッファのGPU常駐化または`ByteAddressBuffer`化は、GPU Driven描画への移行と合わせて検討する。
- **UI・インスタンシングの整理**：UI描画の見直し、および通常描画（`PerObjectBuffer` `b4`）とインスタンシング（`Instances` `t0`）のグローバルBuffer＋Bindless SRV＋`DrawConstants`（`b5`）への統合整理は、Phase 3の`RenderWorld`導入時に行う。
- **稼働中ランタイムエラーの終了方針**：稼働中のD3D12・DXGIの呼び出しの失敗とDescriptorヒープの上限超過は、初期化失敗と同じく`Logger::Fatal`で終了する（[失敗時の扱い](RenderThread.md#スレッド境界ライフサイクル公開制限)）。デバイスを作り直す仕組み（デバイスロストからの復帰）は持たない。

## デバイス要件検査と`Logger::Fatal`の整理

### 要件検査（`DX12Device::CreateDevice`）

- ハードウェアアダプタを高性能順に列挙し、Feature Level `D3D_FEATURE_LEVEL_12_0`でデバイス生成を試行する。
- 生成したデバイスに対して`CheckFeatureSupport`を実行し、Shader Model `D3D_SHADER_MODEL_6_6`以上および`D3D12_RESOURCE_BINDING_TIER_3`以上を満たすか検査する。
- 非対応のアダプタは除外して次の候補へ進み、有効なハードウェアが見つからない場合のWARPフォールバックにも同じ要件検査を適用する。
- 全候補が不適合の場合は、理由を付けて`Logger::Fatal`を呼び、プロセスを終了する。

### `Logger::Fatal`の整理

- `Logger::Fatal`はエンジン内部の初期化失敗・D3D12／DXGIの呼び出しの失敗等の致命異常専用とし、Game境界の`LogAPI::Fatal`および`GameLogger::Fatal`は持たない。
- `Logger::Fatal`は戻らない（`[[noreturn]]`）。記録をログの書き出しスレッドが書き終えるまで上限時間付きで待ち（書き出しスレッド自身が呼んだ場合はその場で書き）、`MessageBoxW`によるエラー通知を表示し、デバッガーが接続されていれば停止したうえで、後始末をせずにプロセスを終了する（`TerminateProcess`を想定）。レンダースレッドの動作中やD3Dのオブジェクトが壊れた状態で、デストラクターやDLLの終了処理を走らせないためである。終了判断を呼び出し元へ返さない。
- 自動テスト（`HESTIA_TEST`）ではダイアログを抑止してよいが、終了する挙動は変えない。`Fatal`の経路を試すテストはgtestのdeath test（`EXPECT_DEATH`）で書き、[LogTests](../../../Test/Hestia_Tests/Source/LogTests.cpp)をこの仕様に合わせる。

## 単一Shader-Visible Descriptor Heap

- `DX12Descriptors`のCPU Master Heap（`m_SRVMasterHeap`）と、`DX12Frames`のフレーム毎`srvVisibleHeap`および`CopyDescriptorsSimple`による複製処理を廃止する。
- 常駐の単一Shader-Visible CBV/SRV/UAV Descriptor Heap（初期上限65,536スロット、定数1箇所で変更可能）へ統合し、TextureやShadowMap生成時に直接SRVを作成して永続SRVインデックス（`uint32_t`）を割り当てる。
- `DX12Frames::BeginDraw`（3Dビューあり時）で単一Shader-Visible Descriptor Heapを`SetDescriptorHeaps`により1回バインドする。
- 影が無効なビューでの毎フレームnull SRV生成を廃止し、初期化時に共用のnull `Texture2DArray<float>` SRVを1スロット確保して参照する（シェーダー側の`shadowCascadeCount == 0`分岐と併用する）。
- フレーム毎複製用の固定枠定数（`DX12_MAX_MATERIAL_COUNT`、`DX12_SYSTEM_TEXTURE_COUNT`、`DX12_MAX_UI_TEXTURE_COUNT`、`DX12_MAX_VIEW_SHADOW_SRV_COUNT`）を撤去する。
- EditorのImGui用SRVヒープは独立維持し、`Editor::RecordOverlay`内で`SetDescriptorHeaps`を切り替えるPhase 1の疎結合構成を保つ。

## Root Signatureとレジスタ配置

`D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED`を有効化し、Descriptor Table 4本（System / Material / UI / ShadowMap）を全廃する。全レジスタを`space0`に統一し、更新頻度の低い順から計7パラメータ（16 DWORDs）に再配置する。Static Samplers（`s0`〜`s5`、`space0`）は維持する。

| RootParam | 種別 | レジスタ | 名前 | 更新頻度・用途 |
| --- | --- | --- | --- | --- |
| `0` | Root CBV | `b0` | `PerFrameBuffer` | フレームごと（`time`） |
| `1` | Root CBV | `b1` | `CameraBuffer` | ビューごと（`view`、`proj`、`cameraPos`） |
| `2` | Root CBV | `b2` | `LightBuffer` | ビュー／カスケードごと（平行光＋Shadow投影＋`shadowMapIndex`） |
| `3` | Root CBV | `b3` | `PerMaterial` | Materialごと（Property定数＋Texture SRVインデックス群） |
| `4` | Root CBV | `b4` | `PerObjectBuffer` | Drawごと（`world`） |
| `5` | Root Constants | `b5` | `DrawConstants` | Drawごと・32bit×4（UIの`mainImageIndex`等） |
| `6` | Root SRV | `t0` | `Instances` | Instanced Drawごと（`StructuredBuffer`、旧`t0, space2`から移動） |

- `DX12Types.h`で`MATERIAL_CONSTANT_BUFFER_REGISTER`（`3`）および`OBJECT_CONSTANT_BUFFER_REGISTER`（`4`）等として一元管理する。
- `MATERIAL_TEXTURE_REGISTER_SPACE`、`INSTANCE_BUFFER_REGISTER_SPACE`、`MAX_MATERIAL_TEXTURE`は廃止する。

## SRV参照とMaterial同期

### SRVの受け渡し経路

| 対象SRV | 受け渡し先 | 解決・設定方法 |
| --- | --- | --- |
| Material Texture | `PerMaterial`（`b3`） | `SyncMaterial`でCBuffer内の各変数オフセットへ`uint`のSRVインデックスを書き込む（未設定・未解決時は`WhiteTexture`） |
| ShadowMap | `LightBuffer`（`b2`） | 既存`shadowPadding`枠を`shadowMapIndex`へ転用し、構造体サイズ（352バイト）を維持する（影無効時は共用null SRV） |
| UI `MainImage` | `DrawConstants`（`b5`） | `UIRenderPass`で0番スロットへ`SetGraphicsRoot32BitConstant`により直接積む |

- 空のTextureは全シェーダーへ配る専用枠を持たず、背景Material（`Sky.matsh`）のTextureプロパティ`_SkyTexture`としてMaterial Textureの経路で渡す（[SkyDome](../SkyDome.md)）。同じTextureを他のMaterialで読む場合は、各Materialに同じTextureを設定する。全体で共有するTextureが必要になったら、名前付きのグローバルなTextureを後で追加する。

- `DX12Frames::BindMainImage`および`m_uiTextureBindings`を撤去する。
- `PerMaterial`定数バッファの転送は現行の1MB Upload Heapページ（`UploadDrawData`）とフレーム内`m_materialBindings`キャッシュを維持し、`BindMaterial`はRoot CBV `b3`設定の1回のみで完結させる。

### Material同期データとテクスチャ上限撤去

- `MaterialSyncData`のTexture配列は固定長`std::array<AssetHandle<Texture>, MAX_MATERIAL_TEXTURE>`から可変長`std::vector<MaterialTextureSync>`（`offset`と`handle`の組）へ変更し、マテリアルあたりのテクスチャ数上限を撤去する。
- `DX12Resources::SyncMaterial`で各Textureハンドルを`DXTexture`へ解決し、`DXMaterial::constantBuffer`の該当`offset`位置へ4バイトのSRVインデックスを書き込む。CPU側の`Material`自体はGPUのSRVインデックスを保持しない。

## Shader Model 6.6と`DXMaterialShaderCompiler`・HLSL記法

- DXCのコンパイルプロファイルを`vs_6_6` / `ps_6_6`へ引き上げる（旧シェーダー記法との後方互換は維持しない）。
- `MaterialShaderParser`は無改造とし、`.matsh`の`Properties`構文（`Texture2D`宣言）をそのまま維持する。

### コンパイラのコード生成とReflection

```hlsl
Texture2D _HestiaGetTexture2D(uint index) { return ResourceDescriptorHeap[index]; }

cbuffer PerMaterial : register(b3)
{
    uint __hestia_srv__BaseMap;
};
#define _BaseMap _HestiaGetTexture2D(__hestia_srv__BaseMap)
```

- 生成ソースの先頭に`_HestiaGetTexture2D`を出力し、`Common.hlsl`を`#include`しないシェーダーでも単体動作させる。
- `Properties`の`Texture2D`は`cbuffer PerMaterial : register(b3)`内に`uint __hestia_srv_<name>;`として配置し、直後に`#define <name> _HestiaGetTexture2D(__hestia_srv_<name>)`を出力する。
- DXC 1.9ではCスタイルキャスト`((Texture2D)ResourceDescriptorHeap[idx])`がInternal Compiler Errorを起こすため、必ず関数経由で取得する。
- `.matsh`ソース自体には`#define`を含めないため、エディタ拡張機能やLSPからは従来通り`Texture2D`型のPropertyとして扱える。
- Reflection（`MergeMaterialReflection`）はTextureプロパティを`"__hestia_srv_" + name`のCBuffer変数として照合し、`offset`と`size`（`4`）を取得する（`m_resourceSlot`は廃止）。

### 共通HLSLと組み込みシェーダー

- `Common.hlsl`に汎用関数（`template<typename T> T GetResource(uint index)`、`GetTexture2D(uint index)`、`GetTexture2DArrayFloat(uint index)`）とサンプリング補助（`Sample2D(uint index, SamplerState s, float2 uv)`等）を定義する。
- `ShadowMap`・`MainImage`も同様にCBuffer / Root Constants内の`uint`インデックス＋関数マクロで定義を統一する。空のTextureは`Sky.matsh`のプロパティ`_SkyTexture`とし、正距円筒のサンプリング関数`SampleSky`も`Common.hlsl`ではなく`Sky.matsh`に置く。
- 組み込み`.matsh`（`DefaultPBR`・`Unlit`・`Unlit_Inst`・`Missing`・`Sky`・`Sprite`・`UI`）を新レジスタ配置およびSM 6.6前提へ更新する。

## 検証と成立条件

- `BuildSolution.cmd`による全3構成（Editor / Development / Shipping x64）のビルドが通ること。
- 自動テスト（更新後の`LogTests`、`DX12BackendIntegration`、`AssetGraphicsFixture`、`MaterialShaderLoaderTest`等）が全件通過すること。
- Editor・Game両構成で3D（PBR / Unlit / Instancing / Shadow / Sky）・UI（`MainImage`）・ImGuiマルチビューポートが正常に描画され、D3D12 Debug Layerのエラーおよび警告が発生しないこと。
- 要件検査・非対応アダプタ除外・`Logger::Fatal`経路（自動テスト時はダイアログなしでプロセスが終了することをdeath testで確認）が期待通り動作すること。

## 関連リンク

- [設計方針](../../DesignPrinciples.md)
- [全体設計](../../Architecture.md)
- [最低デバイス要件](../SystemRequirements.md)
- [レンダースレッド分離の設計](RenderThread.md)
- [RenderWorldとカリングの設計](RenderWorld.md)
- [自由定義InstancedStructと自動インスタンシングの設計](InstancedStruct.md)
- [MaterialShaderの設計](../MaterialShader.md)
- [RenderPass](../RenderPass.md)
- [DX12Device](../../../Engine/Source/Graphics/DX12Device.cpp)
- [DX12Descriptors](../../../Engine/Source/Graphics/DX12Descriptors.cpp)
- [DX12Pipelines](../../../Engine/Source/Graphics/DX12Pipelines.cpp)
- [DX12Frames](../../../Engine/Source/Graphics/DX12Frames.cpp)
- [DX12Resources](../../../Engine/Source/Graphics/DX12Resources.cpp)
- [DXMaterialShaderCompiler](../../../Engine/Source/Graphics/DXMaterialShaderCompiler.cpp)
- [Common.hlsl](../../../BuiltinAssets/Shaders/Common.hlsl)
- [Shadow.hlsl](../../../BuiltinAssets/Shaders/Shadow.hlsl)
