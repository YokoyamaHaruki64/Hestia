# レンダースレッド分離と描画境界の設計

## 目的とロードマップの位置づけ

描画CPU負荷の削減と並列化を進めるため、Hestiaの描画アーキテクチャを以下の4段階で刷新する。本ドキュメントは**Phase 1（依存の逆転＋レンダースレッド分離）**の契約を定める。

| フェーズ | 内容 | 狙い |
| --- | --- | --- |
| **Phase 1（本設計）** | **Editor依存の逆転 ＋ レンダースレッド分離** | GraphicsとEditorの結合を断ち、メイン／レンダーの2スレッドパイプラインを現行描画・既存テストのまま成立させる |
| Phase 2 | Bindless移行 | [最低デバイス要件](../SystemRequirements.md)（SM 6.6 / Tier 3）を前提に単一Shader-Visible Heap化し、毎フレームの`CopyDescriptorsSimple`を廃止する |
| Phase 3 | `RenderScene`（SoA・Static / Dynamic 2列）＋ フラスタムカリング | レンダースレッド専有のSoA構造で静止物の再提出をなくし、ビュー・カスケード単位のカリングを行う |
| Phase 4 | Copy Queue導入（必要時） | `DX12Resources`内部に閉じたまま、非同期転送が必要な段階で対応する |

先にPhase 1でスレッド境界とコマンド受け渡しを固定しておくことで、Phase 2・3の機能追加を最初からレンダースレッド専有として実装でき、二重変更を防ぐ。

## 依存の逆転（Editor → `GraphicsSystem`）

`GraphicsSystem`、`DX12Backend`、`DX12Frames`、`DX12Presentation`から`Editor*`および`HESTIA_EDITOR`によるEditor固有の分岐を撤去する。`GraphicsSystem`はEditor・ImGui・UI専用抽象（`IOverlay`等）を一切知らず、以下の汎用機能だけを提供する。

- **オフスクリーンビュー管理**：Game / Scene等の描画ビューについて、登録・リサイズ・カメラ定数と描画要求の受け付け・描画済み色テクスチャのSRV取得を行う。
- **Present前の汎用カスタム描画コマンド投入**（UEの`ENQUEUE_RENDER_COMMAND`型）：メインスレッドからレンダースレッド実行用のコマンドを2つのフック点へ積めるようにする。
  1. **メインCommandList記録フック**：`PresentContext`（`ID3D12GraphicsCommandList*`、確定済みBackBuffer RTV、各ビューの`D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE`遷移済みテクスチャ情報）を受け取り、BackBuffer等へのカスタム記録を行う。
  2. **メイン送信後・フレームFence Signal前フック**：メインCommandListの`ExecuteCommandLists`後、フレームFenceの`Signal`前に実行される。追加CommandListの送信や外部ウィンドウのPresentに使う。
- **同期バリア`Flush()`**：レンダースレッドの未処理コマンドをすべて消化し、待機状態に入るまでメインスレッドを止める。

カスタム描画コマンドが投入されないフレーム（Development / Shipping / Test構成）では、従来どおりGameビューのColorをBackBufferへコピーして`Present`する。

## スレッド所有と境界（`GraphicsSystem` ↔ `DX12Backend`）

スレッドの境界は`GraphicsSystem`（メインスレッド窓口）と`DX12Backend`（レンダースレッド専有）の間に置く。

| スレッド | 所有・実行対象 | 責務 |
| --- | --- | --- |
| **メインスレッド** | `Engine`、ECS、`GameRuntime`、`AssetSystem`、`SceneSystem`、`Editor`（UI構築・Win32）、`GraphicsSystem` | ゲーム更新、UI構築、描画要求とフレームパケットの組み立て、コマンド投入 |
| **レンダースレッド** | `DX12Backend`（単一のDirect `ID3D12CommandQueue`、メインSwapChain、共有Fence、`FrameContext`、`DX12Resources`、`DX12Pipelines`、`IRenderPass`群） | リソースUpload、パス解決・記録、カスタムPresentコマンド実行、Queue送信・`Signal`・`Present` |

Direct QueueとメインSwapChainはレンダースレッド上の1系統に統一する。これによりRenderDoc / PIXでの1フレームキャプチャとフレームペーシングの整合性を保つ。

## フレーム同期とフレームパケット

### 1フレーム先行パイプライン

メインスレッド（Frame N+1の更新）とレンダースレッド（Frame Nの描画）を最大1フレーム差で並列実行する。

- CPU側のフレームパケット（および`FrameContext`）は`DX12_FRAME_COUNT`（2枠）のダブルバッファで管理する。
- メインスレッドはフレーム提出時、次のパケット枠がまだレンダースレッドで消費中であればその完了のみ待つ（通常は1フレーム分並走した後にのみ同期点に当たる）。

### メインスレッド参照の完全値化

描画中にレンダースレッドがメイン側のグローバル状態やポインタを直接読まないよう、フレーム提出時に必要な情報をフレームパケットへ値で詰める。

- `totalTime`（`TimeSystem::TotalTime()`）
- `skyTexture`（`SceneSystem::GetSettings().m_skyTexture`を解決した`const Texture*`、未設定時は`nullptr`）
- メインウィンドウの可視判定・クライアント寸法（`IsIconic` / `GetClientRect`の結果）
- 表示対象ビュー一覧（Game / Scene等の識別子、`CameraConstants`、`CameraClearMode`、要求寸法）
- `DirectionalLightData`、描画提出列（`RenderData`および`UIRenderContext`）、Present用カスタムコマンド

### `Flush()`の契約

`GraphicsSystem::Flush()`はコマンドキュー末尾に同期コマンドを積み、未処理のフレーム描画やUploadをすべて消化してレンダースレッドが待機状態に入るまでメインスレッドをブロックする。リソースの破棄や再作成を伴う操作前にはGPU完了待ち（`WaitForGPU`）も含める。

`Flush()`は画面リサイズ、システム終了、ImGuiマルチビューポートのウィンドウ構造変更などの低頻度イベント専用とし、通常フレームでは呼び出さない。

## リソース同期（Mesh / Texture / Material / MaterialShader）

既存の寿命契約（CPU Assetは`AssetSystem::Finalize()`まで、`GPUResourceStorage`上のGPU資源は`std::unique_ptr`で保持され`DX12Resources::Finalize()`までアドレスが不変で、終了順は`GraphicsSystem::Finalize()` → `AssetSystem::Finalize()`）を前提とする。そのためフレームパケットや`DXMaterial`内では都度Handle検索を行わず、解決済みポインタをそのまま扱う（将来、個別アンロードを導入する際は状態管理とGPU完了待ちの遅延破棄で対応する）。

| リソース | メイン側 | レンダー側 | 同期方針 |
| --- | --- | --- | --- |
| Mesh | `AssetStorage<Mesh>` | `DX12Resources::m_gpuMeshes` | `UploadMesh`でコマンド投入し、CPU側記録の完了と戻り値`bool`を待つ |
| Texture | `AssetStorage<Texture>` | `DX12Resources::m_gpuTextures` | `UploadTexture`でコマンド投入し、CPU側記録の完了と戻り値`bool`を待つ |
| Material | `AssetStorage<Material>` | **`DXMaterial`（新設）** | 登録時・Property/Shader変更時にスナップショットを非同期コマンドで同期 |
| MaterialShader | `AssetStorage<MaterialShader>` | `DX12Pipelines` | ロード後不変のため読み取りのみ安全 |

### Mesh / Textureのアップロード

- `AssetLoader<Texture>`は入力画素を一時バッファで渡し、復帰後に即解放する。また`UploadMesh` / `UploadTexture`は成否`bool`を返す契約を持つ。
- そのためPhase 1では、レンダースレッドのキューへ投入して**CPU側の記録と`ExecuteCommandLists`が終わるまで待つ**（`WaitForGPU`によるGPU転送完了までは待たない）。余分な画素コピーを増やさず、既存契約とテストを維持する。
- 将来非同期ストリーミングやCopy Queueへ移行する際も、`DX12Resources`内部の実装差し替えとして閉じる。

### Materialスナップショット（`DXMaterial`）

- 現行では描画記録中にCPU側`Material`の定数バッファやTexture名を直接参照しているため、Material EditorやScriptからの変更と競合し得る。
- レンダースレッド専有の`DXMaterial`（`const MaterialShader*`、定数バッファのバイト列コピー、同期時に解決済みのスロット番号ごとの`const DXTexture*`配列（未解決時は白Textureへフォールバック））を`DX12Resources`に持つ。
- Materialの登録時および変更時（dirty時）にスナップショットをレンダースレッドへ同期し、レンダースレッドはCPU側`Material`に直接触れない。これによりデータ競合をなくしつつ、毎フレームのProperty名検索を省き、Phase 2（Bindless）への移行も手戻りなく行える。

### MissingMaterialの事前ロード

- 描画中の遅延`AssetSystem::Load`を廃止し、初期化時にメインスレッドでMissingMaterialを事前ロードして解決済みの`const Material*`（および対応する`DXMaterial`）を`DX12Backend`へ渡す。

## EditorとImGuiマルチビューポートの接続

`ThirdParty/Source/ImGui/`は無改造のまま維持し、Editor側でマルチビューポートのコールバックをラップして接続する。

### 1. 低頻度3コールバックの`Flush()`ラップ

`Editor::Initialize`内で`ImGui_ImplDX12_Init`を呼んだ直後、`ImGui::GetPlatformIO()`の以下5関数を保存し、ウィンドウ構造が変わる3つを`GraphicsSystem::Flush()`付きラッパーへ差し替える。

- `Renderer_CreateWindow`：`GraphicsSystem::Flush()`後に元の関数を呼ぶ
- `Renderer_SetWindowSize`：`GraphicsSystem::Flush()`後に元の関数を呼ぶ
- `Renderer_DestroyWindow`：`GraphicsSystem::Flush()`後に元の関数を呼ぶ
- `Renderer_RenderWindow` / `Renderer_SwapBuffers`：元の関数ポインタを保存し、レンダースレッド側のフックで呼ぶ

ウィンドウを新規分離・リサイズ・閉鎖するフレーム以外では発火しないため、通常フレームの並列性には影響しない。

### 2. 動的テクスチャ更新の先行確定

フォントアトラス生成やAssetBrowserアイコン登録等で`ImGui::GetPlatformIO().Textures`に`Status != ImTextureStatus_OK`の項目があるフレームのみ、スナップショット作成前に`GraphicsSystem::Flush()`を行って`ImGui_ImplDX12_UpdateTexture`を完了させる。通常フレームは全項目が`OK`のため素通りする。

### 3. `ImDrawData`スナップショットと`proxyViewport`

- メインスレッドでは`ImGui::Render()`と`ImGui::UpdatePlatformWindows()`までを実行し、`ImGui::RenderPlatformWindowsDefault()`は呼ばない。
- メインビューポートおよび全サブビューポートの`ImDrawData`（頂点・インデックス・DrawCmd等）をディープコピーする。コピー時に`ImDrawCmd::TexRef`を確定済みのGPU SRVハンドル値（`ImTextureRef(pcmd->GetTexID())`）へ解決し、スナップショットの`Textures`は`nullptr`とする。
- サブビューポート描画時に元の`ImGuiViewport*`へ書き込むと次フレームのメインスレッドと競合するため、レンダースレッドのスタック上にローカルな`ImGuiViewport proxy{}`を構築し、`imgui_impl_dx12`が参照する**`Flags`・`RendererUserData`・`DrawData`**の3項目のみ設定して保存済みの`Renderer_RenderWindow` / `Renderer_SwapBuffers`を呼ぶ。

### 4. フレーム末尾の実行順序とビューSRV

レンダースレッド上のフレーム末尾は、現行と等価な次の順序で実行する。

1. 3Dビュー（Game / Scene等）を描画し、Colorを`D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE`へ遷移させ、メインBackBuffer RTVを確定する。
2. フック1（メインCommandList記録）を実行し、メインビューポートの`ImDrawData`スナップショットを記録する。
3. メインCommandListを`Close` → `ExecuteCommandLists`する。
4. フック2（メイン送信後・Signal前）を実行し、サブビューポートの`ImDrawData`スナップショットを`proxyViewport`経由で描画・`Present`する。
5. フレームFenceを`Signal`し、メインSwapChainを`Present`する。

Game / SceneビューのEditor用SRVは既存の固定予約スロット（0 / 1）を維持し、リサイズ時はレンダースレッド側で固定スロットへ`CreateShaderResourceView`を張り替える。

## Profilerと成立条件

### Profiler

- レンダースレッド上で計測する`DrawCPU`や`GPUWait`の区間時間は、対応するフレーム番号に紐付けて[Profiler](../Profiler.md)の履歴へ集約する方針とする（集計・表示の細部は実装時に`Profiler.md`へ反映する）。

### Phase 1の成立条件

- Editor、Development、Shippingの各構成および既存自動テストで描画結果と挙動が一致すること。
- Editorのドッキング・マルチビューポート（切り離し・リサイズ・閉鎖）・Material編集・Play / Stop / Compileでクラッシュや表示崩れがないこと。
- D3D12 Debug Layerで警告・エラーが出ず、データ競合が発生しないこと。

## 関連リンク

- [設計方針](../../DesignPrinciples.md)
- [全体設計](../../Architecture.md)
- [最低デバイス要件](../SystemRequirements.md)
- [RenderPass](../RenderPass.md)
- [MaterialShader](../MaterialShader.md)
- [Editorの設計](../Editor.md)
- [Profiler](../Profiler.md)
- [AssetSystem](../AssetSystem.md)
- [未決事項](../../OpenDecisions.md)
- [GraphicsSystem](../../../Engine/Source/Graphics/GraphicsSystem.cpp)
- [DX12Backend](../../../Engine/Source/Graphics/DX12Backend.cpp)
- [DX12Frames](../../../Engine/Source/Graphics/DX12Frames.cpp)
- [DX12Resources](../../../Engine/Source/Graphics/DX12Resources.cpp)
- [Editor](../../../Engine/Source/Editor/Editor.cpp)
- [imgui_impl_dx12](../../../ThirdParty/Source/ImGui/backends/imgui_impl_dx12.cpp)
