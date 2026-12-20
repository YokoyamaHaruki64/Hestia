# レンダースレッド分離と描画境界の設計

## 目的と段階方針

描画CPU負荷の削減と並列化を4段階で進める。本ドキュメントは**Phase 1**の契約を定める。

1. **Phase 1（本設計）**：Editor依存の逆転＋レンダースレッド分離（現行描画・既存テスト維持）
2. **Phase 2**：[最低デバイス要件](../SystemRequirements.md)（SM 6.6 / Tier 3）前提の[Bindless移行](Bindless.md)（単一Shader-Visible Heap化）
3. **Phase 3**：レンダースレッド専有の[`RenderWorld`](RenderWorld.md)（SoA・Static / Dynamic 2列）＋フラスタムカリング
4. **Phase 4**：必要時のCopy Queue導入（`DX12Resources`内部で完結）

## スレッド境界・ライフサイクル・公開制限

境界は`GraphicsSystem`（メインスレッド窓口）と`DX12Backend`（レンダースレッド専有）の間に置き、Direct QueueとメインSwapChainはレンダースレッド上の1系統に統一する。

| スレッド | 所有・実行対象 | 主な責務 |
| --- | --- | --- |
| **メインスレッド** | `Engine`、ECS、`GameRuntime`、`AssetSystem`、`SceneSystem`、`Editor`、`GraphicsSystem` | ゲーム更新、UI構築、CPU Asset参照解決、スロットへの投入 |
| **レンダースレッド** | `DX12Backend`（Queue、SwapChain、Fence、`FrameContext`、`DX12Resources`、`DX12Pipelines`、`IRenderPass`群） | 常駐消化、Upload、GPUオブジェクト最終解決、描画記録、`Present` |

- **起動と終了**：メインスレッドで`DX12Backend::Initialize`とMissingMaterialの事前設定を完了し、初期化中限定で`ID3D12Device*`・`ID3D12CommandQueue*`を外部初期化へ渡してから常駐レンダースレッドを起動する。終了時は`Flush(true)`→外部ツール終了→停止通知・`join()`→メインスレッドで`DX12Backend::Finalize`の順に閉じる。
- **DX12公開境界**：`GraphicsSystem`に非スレッドセーフな生Getter（`GetCommandQueue()`、`GetCommandList()`等）は置かず、初期化中の限定貸与と`OverlayContext`での一時貸与に絞る（`DX12Backend`が公開するのは初期化時の貸与に使う`GetDevice()`・`GetCommandQueue()`だけとする）。

## 入出力モデル（Editor依存の撤去）

`GraphicsSystem`・`DX12Backend`・`DX12Frames`・`DX12Presentation`から`Editor*`・`HESTIA_EDITOR`・`Editor/Profiler.h`・`DX12View`・`DX12ShadowMap`を撤去し、カメラの入力と出力先（`RenderTarget`）で組み立てる。

- **初期化**：`Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize = {})`とし、BackBuffer RTVを常に作成する。
- **`RenderTarget`の2層管理**：メイン側`RenderTarget`は論理設定（寸法・フォーマット・ArraySize）を持ち、`Resize(width, height)`時のみ`ResizeRenderTargetCommand`を送る。レンダー側`DXRenderTarget`は`const RenderTarget*`をキーにColor・Depth・RTV・DSV・Viewport・Scissor・現在状態を保持し、`TransitionColor` / `TransitionDepth`で必要時のみバリアを発行する。ShadowMapはColorなし・Depth 4スライスの独立した`DXRenderTarget`とする。再生成はレンダースレッド側で`WaitForGPU()`後に行う。
- **カメラ入力とPass受け渡し**：`CameraSubmission`（出力先`const RenderTarget*`、`CameraConstants`、`CameraClearMode`、`bool renderUI`）で提出し、未提出の出力先は描かない。Pass間は固定構造体`PassTargets`（`color`、`shadowMap`）を`RenderPassRecordContext`に載せて受け渡す。
- **最終出力（`SetPresentTarget`×`AddOverlayHook`）**：BackBufferコピー指定とカスタム描画フック（複数登録可・追加順実行）を独立して組み合わせる。

| `SetPresentTarget` | `AddOverlayHook` | 動作 | 主な用途 |
| --- | --- | --- | --- |
| 指定あり | なし（空） | 出力先をBackBufferへコピー→`Present` | 通常のGame構成 |
| 指定あり | あり | BackBufferへコピー→`D3D12_RESOURCE_STATE_RENDER_TARGET`へ遷移→登録順に`RecordMain`→`Present` | Game画面＋オーバーレイ |
| なし（`nullptr`） | あり | BackBufferをクリア→登録順に`RecordMain`→`Present` | Editor構成（ImGui） |
| なし（`nullptr`） | なし（空） | オフスクリーン描画のみ（`Present`なし） | ヘッドレス検証等 |

`IOverlayHook`は、BackBuffer RTV確定後（`Close`前）に`OverlayContext`（`device`、`commandList`、`backBufferRtv`、`GetColor(const RenderTarget*)`）を受ける`RecordMain`と、メイン`ExecuteCommandLists`直後（`Signal`前）に走る`PostExecute`の2フックを持つ。

## 2枠リングバッファとフレームパケット

コマンド列（`m_commands`）、フレームパケット（`m_packet`）、計測結果（`m_timings`）を`DX12_FRAME_COUNT`（2枠）の`FrameSlot`配列`m_slots`にまとめ、`m_writeIndex`（初期`0`）と`m_readIndex`（初期`DX12_FRAME_COUNT`＝空）の2変数で同期する。

- **コマンド（`IRenderCommand`）**：処理本体は`DX12Backend`に置き、コマンドは引数運搬とメソッド呼び出しの薄い通知とする。フレーム中、メインは`m_slots[m_writeIndex]`へロックなしで書き込む。
- **引き渡しと消化**：`Render()`はロック下で`submitted = m_writeIndex`を確定して`m_writeIndex`を進め、休止中（`m_readIndex == DX12_FRAME_COUNT`）なら`m_readIndex = submitted`として`notify_one()`し、満杯（`m_writeIndex == m_readIndex`）のときだけ待機する。レンダースレッドは起床後に`DX12Backend::Update()`→`m_commands`順次実行（直後に`reset()`）→`RenderFrame`→`Clear()`（失敗・スキップ時も必須）を行い、`nextRead == m_writeIndex`なら`m_readIndex = DX12_FRAME_COUNT`へ戻して寝る。

| 状況 | indexの状態 | 起きること | ボトルネック |
| --- | --- | --- | --- |
| **レンダーが追いつく**（未処理0） | `nextRead == m_writeIndex`→`m_readIndex = DX12_FRAME_COUNT` | レンダーが休止し、メインの次フレーム提出で即起床 | メイン律速 |
| **通常並走中**（未処理1） | `m_readIndex != DX12_FRAME_COUNT`かつ`m_writeIndex != m_readIndex` | 互いのスロットに触れずロックなしで完全並走 | 待ちなし |
| **メインが追いつく**（未処理2） | `m_writeIndex == m_readIndex` | 2枠目提出後にメインが待機。レンダーは休まず次枠へ直行 | レンダー／GPU律速 |
| **`Flush(waitForGpu)`** | `m_readIndex == DX12_FRAME_COUNT`まで待機 | 提出済み枠の全消化を待つ（`waitForGpu`時は`WaitForGPU()`も実行） | 低頻度イベントのみ |

- **イベント駆動コマンド（変化時のみ投入）**：`WM_SIZE`（最小化は`0, 0`）→`ResizeBackBufferCommand`、`RenderTarget::Resize`→`ResizeRenderTargetCommand`、空テクスチャ変更→`SetSkyTextureCommand`、Material変更→`SyncMaterialCommand`、Upload→`UploadMeshCommand` / `UploadTextureCommand`。
- **`RenderFramePacket`（毎フレーム値のみ・コピー0回）**：`frameNumber`、`totalTime`、`cameras`、`light`、`m_renderQueue`・`m_rendererContexts`（UI刷新はPhase 2以降）、`overlayHooks`。

## リソース同期

CPU Asset（`AssetSystem::Finalize()`まで）と`GPUResourceStorage`（`std::unique_ptr`で`Finalize()`まで）のアドレス不変を前提に、**メインでCPU Assetポインタまで解決し、レンダーでGPUオブジェクトへ最終解決する**（将来のアンロードは状態管理＋遅延破棄で対応）。

| リソース | 同期方針 |
| --- | --- |
| Mesh | `UploadMesh`で`const Mesh*`を`m_commands`へ投入（解放不要・失敗ログはレンダー側） |
| Texture | `UploadTexture`で画素所有者（`DirectX::ScratchImage`等）ごと投入し、Upload Heapコピー完了直後の`reset()`で即解放 |
| Material | `Material`の`m_dirty`と`static std::vector<Material*> s_dirtyMaterials`（`~Material()`で解除）で変更を集約し、`GraphicsSystem::Render()`先頭で`SyncMaterial`を積んでレンダー専有の`DXMaterial`（`shader`・定数バイト列・解決済み`const DXTexture*`配列）へ同期（`Material`は`GraphicsSystem`へ依存しない） |
| MaterialShader | ロード後不変のため読み取りのみ安全（MissingMaterialは初期化時に`DX12Backend`へ直接設定） |

## EditorとImGuiマルチビューポート

`ThirdParty/Source/ImGui/`は無改造とし、Editor側に`EditorOverlayHook`を実装する。

- **低頻度`Flush()`ラップ**：`Renderer_CreateWindow` / `Renderer_SetWindowSize` / `Renderer_DestroyWindow`は`GraphicsSystem::Flush()`後に元の関数を呼ぶ。`ImGui::GetPlatformIO().Textures`に`Status != ImTextureStatus_OK`があるフレームもスナップショット前に`Flush()`して更新を完了する。
- **スナップショット描画**：メインで`ImGui::Render()`＋`UpdatePlatformWindows()`を実行し、全ビューポートの`ImDrawData`をディープコピーする（`TexRef`はGPU SRV値へ解決し`Textures = nullptr`）。サブビューポートはスタック上の`ImGuiViewport proxy{}`（`Flags`・`RendererUserData`・`DrawData`のみ設定）経由で保存済み`Renderer_RenderWindow` / `Renderer_SwapBuffers`を呼ぶ。
- **フレーム末尾の順序**：①各カメラ描画→`D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE`遷移・BackBuffer準備 → ②`RecordMain`で`OverlayContext::GetColor`の差分時のみ固定SRVスロット（0 / 1）を張り替え、`commandList != nullptr`ならメイン記録 → ③BackBufferを`D3D12_RESOURCE_STATE_PRESENT`へ遷移→`Close`・`ExecuteCommandLists` → ④`PostExecute`でサブビューポート描画・`Present` → ⑤`Signal`・メイン`Present`。

## Profilerと成立条件

- レンダースレッドが`DX12Backend`内で記録した`RenderTimings`（`m_frameNumber`・`m_drawCpuMs`・`m_overlayRenderMs`・`m_gpuWaitMs`）を`FrameSlot`経由で持ち帰り、枠再利用時にメインスレッドが追加ロックなしで読み取って[Profiler](../Profiler.md)履歴へ集約する（非Editor構成では計測しない）。
- **成立条件**：Editor（ドッキング・マルチビューポート・リサイズ・Material編集・Play/Stop/Compile）・Development・Shipping・自動テストで挙動と描画結果が一致し、D3D12 Debug Layerのエラー・警告およびデータ競合がないこと。

## 関連リンク

- [設計方針](../../DesignPrinciples.md)
- [全体設計](../../Architecture.md)
- [最低デバイス要件](../SystemRequirements.md)
- [Bindless移行の設計](Bindless.md)
- [RenderWorldとカリングの設計](RenderWorld.md)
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
