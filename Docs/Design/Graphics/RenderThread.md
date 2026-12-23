# レンダースレッド分離と描画境界の設計

## 目的と段階方針

描画CPU負荷の削減と並列化を4段階で進める。本ドキュメントは**Phase 1**の契約を定める。

1. **Phase 1（本設計）**：Editor依存の逆転＋レンダースレッド分離（現行描画・既存テスト維持）
2. **Phase 2**：[最低デバイス要件](../SystemRequirements.md)（SM 6.6 / Tier 3）前提の[Bindless移行](Bindless.md)（単一Shader-Visible Heap化）
3. **Phase 3**：レンダースレッド専有の[`RenderWorld`](RenderWorld.md)（SoA・Static / Dynamic 2列）＋フラスタムカリング
4. **Phase 4**：必要時のCopy Queue導入（`DX12Resources`内部で完結。時期と方式は非同期ロードの設計で決める。[転送のまとめ送信](#転送のまとめ送信)を参照）

## スレッド境界・ライフサイクル・公開制限

境界は`GraphicsSystem`（メインスレッド窓口）と`DX12Backend`（レンダースレッド専有）の間に置き、Direct QueueとメインSwapChainはレンダースレッド上の1系統に統一する。

| スレッド | 所有・実行対象 | 主な責務 |
| --- | --- | --- |
| **メインスレッド** | `Engine`、ECS、`GameRuntime`、`AssetSystem`、`SceneSystem`、`Editor`、`GraphicsSystem` | ゲーム更新、UI構築、CPU Asset参照解決、スロットへの投入 |
| **レンダースレッド** | `DX12Backend`（Queue、SwapChain、Fence、`FrameContext`、`DX12Resources`、`DX12Pipelines`、`IRenderPass`群） | 常駐消化、Upload、GPUオブジェクト最終解決、描画記録、`Present` |

- **起動と終了**：メインスレッドで`DX12Backend::Initialize`を完了し、初期化中限定で`ID3D12Device*`・`ID3D12CommandQueue*`を外部初期化（EditorのImGui）へ貸す。外部初期化の直後、AssetDB・ECS・起動Sceneの読み込みより前に常駐レンダースレッドを起動する。終了時は`Flush(true)`→外部ツール終了→停止通知・`join()`→メインスレッドで`DX12Backend::Finalize`の順に閉じる。
- **コマンド経路への一本化**：レンダースレッドの起動後は、Mesh・Textureの転送、描画先のResize、MissingMaterialの設定を含むすべてのGPU操作をコマンドとして`m_slots`へ積み、レンダースレッドが実行する。起動前に`DX12Backend`を直接呼ぶ経路と、`Render()`での暗黙の起動は持たない。起動Sceneの読み込みで積まれた転送は、最初のフレームの先頭でまとめて実行される。
- **初期化中の貸与**：Queueは2つのスレッドから同時に使えないため、外部初期化へDevice・Queueを貸すのはレンダースレッドの起動前に限る。`GetInitDevice`／`GetInitCommandQueue`はこの時間帯だけ有効で、起動後の呼び出しは契約違反とする。Backendの初期化時にゲーム描画先を作る処理（`initialGameSize`）もこの時間帯に行う。最初のフレームまでの描画先の扱いは、実装時に実機で確認する。
- **DX12公開境界**：`GraphicsSystem`に非スレッドセーフな生Getter（`GetCommandQueue()`、`GetCommandList()`等）は置かず、初期化中の限定貸与と`OverlayContext`での一時貸与に絞る（`DX12Backend`が公開するのは初期化時の貸与に使う`GetDevice()`・`GetCommandQueue()`だけとする）。
- **型の置き場所**：スレッドをまたぐ型（`CameraSubmission`・`UIDrawItem`・`RenderFramePacket`・`StaticRenderableData`）と`DX12_FRAME_COUNT`は、d3d12を含まない`RenderSubmission.h`に置く。Dynamicの配列（`RenderObjects`）と行の番号は、ECSのComponentからも使うため`RenderObjects.h`に分ける。GPUの型（`DXMesh`・`DXMaterial`・`ComPtr`を使う型）は`DX12Types.h`に置く。`GraphicsSystem.h`は`RenderSubmission.h`だけを含み、`ID3D12Device`などは前方宣言にする。どの型がスレッドをまたぐかをファイルの境界で示すための分割で、Engineの`pch.h`が`<d3d12.h>`を含むため、コンパイル時間や見える範囲を減らす目的ではない。
- **失敗時の扱い**：D3D12・DXGIの呼び出しの失敗（生成・`Signal`・Resize・`Present`を含む）とDescriptorヒープの上限超過は、どのスレッドで起きても`Logger::Fatal`で終了する。デバイスを作り直す仕組みを持たないためで、`CheckDX12Result`と個別の`MessageBox`による通知も`Fatal`へ揃える。`Fatal`は呼び出したスレッドでダイアログを出してそのまま終了するため、メインスレッドへ通知を中継する仕組みは持たない。

## 入出力モデル（Editor依存の撤去）

`GraphicsSystem`・`DX12Backend`・`DX12Frames`・`DX12Presentation`から`Editor*`・`HESTIA_EDITOR`・`Editor/Profiler.h`・`DX12View`・`DX12ShadowMap`を撤去し、カメラの入力と出力先（`RenderTarget`）で組み立てる。

- **初期化**：`Initialize(HWND hWnd, int width, int height, Vector2 initialGameSize = {})`とし、BackBuffer RTVを常に作成する。
- **`RenderTarget`の2層管理**：メイン側`RenderTarget`は論理設定として寸法だけを持ち、`Resize(width, height)`時のみ`ResizeRenderTargetCommand`を送る。フォーマットはPSOと合わせてColorを`R8G8B8A8`、Depthを`D24`に固定し、フォーマットとArraySizeの指定はRenderTextureの導入時にPSOと一緒に設計する（固定のPSOと食い違う指定を受け付けないため、それまでは持たない）。レンダー側`DXRenderTarget`は`const RenderTarget*`をキーにColor・Depth・RTV・DSV・Viewport・Scissor・現在状態を保持し、`TransitionColor` / `TransitionDepth`で必要時のみバリアを発行する。ShadowMapはColorなし・Depth 4スライスの独立した`DXRenderTarget`とする。再生成はレンダースレッド側で`WaitForGPU()`後に行う。
- **カメラ入力とPass受け渡し**：`CameraSubmission`（出力先`const RenderTarget*`、`CameraConstants`、`CameraClearMode`、背景Material`const Material*`、`bool renderUI`）で提出し、未提出の出力先は描かない。背景Materialは毎フレーム提出で渡し、レンダー側は他のMaterialと同じく`DXMaterial`へ解決する（[SkyDome](../SkyDome.md)）。Pass間は固定構造体`PassTargets`（`color`、`shadowMap`）を`RenderPassRecordContext`に載せて受け渡す。
- **ゲームカメラ（1台前提）**：ゲーム描画に使う有効なCameraは1台とし、複数ある場合は最後に処理されたCameraを採用する。`GraphicsSystem`はゲームカメラを`CameraSubmission`の形で組み立てて返す関数を1つ持ち、ゲーム描画先への自動提出と、自動提出を止めて自分で提出するEditor（Gameビューの提出とSceneビューでの背景Materialの借用）の両方がこれを使う。カメラ定数・クリアモード・名前を個別に返すGetterは持たない。2台以上のカメラが必要になったら、先にRenderTextureとカメラの出力先指定を設計する。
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

- **コマンド（`IRenderCommand`）**：処理本体は`DX12Backend`に置き、コマンドは引数運搬とメソッド呼び出しの薄い通知とする。種類ごとのクラスと実行順（`RenderCommandOrder`）の対応をコードで読めるよう、クラスの形を保つ。フレーム中、メインは`m_slots[m_writeIndex]`へロックなしで書き込む。
- **書き込みスロット番号（`GetWriteSlotIndex`）**：メインスレッドがレンダースレッドへ渡すデータを書く今フレームのスロット番号を返す。`DX12_FRAME_COUNT`個の枠のどれに書くかを示す汎用の契約で、Editorはフレームごとのスナップショットの添字に使う。
- **引き渡しと消化**：`Render()`はロック下で`submitted = m_writeIndex`を確定して`m_writeIndex`を進め、休止中（`m_readIndex == DX12_FRAME_COUNT`）なら`m_readIndex = submitted`として`notify_one()`し、満杯（`m_writeIndex == m_readIndex`）のときだけ待機する。レンダースレッドは起床後に`DX12Backend::Update()`→`m_commands`順次実行（直後に`reset()`）→`RenderFrame`→`Clear()`（失敗・スキップ時も必須）を行い、`nextRead == m_writeIndex`なら`m_readIndex = DX12_FRAME_COUNT`へ戻して寝る。

| 状況 | indexの状態 | 起きること | ボトルネック |
| --- | --- | --- | --- |
| **レンダーが追いつく**（未処理0） | `nextRead == m_writeIndex`→`m_readIndex = DX12_FRAME_COUNT` | レンダーが休止し、メインの次フレーム提出で即起床 | メイン律速 |
| **通常並走中**（未処理1） | `m_readIndex != DX12_FRAME_COUNT`かつ`m_writeIndex != m_readIndex` | 互いのスロットに触れずロックなしで完全並走 | 待ちなし |
| **メインが追いつく**（未処理2） | `m_writeIndex == m_readIndex` | 2枠目提出後にメインが待機。レンダーは休まず次枠へ直行 | レンダー／GPU律速 |
| **`Flush(waitForGpu)`** | `m_readIndex == DX12_FRAME_COUNT`まで待機 | 提出済み枠の全消化を待つ（`waitForGpu`時は`WaitForGPU()`も実行） | 低頻度イベントのみ |

- **イベント駆動コマンド（変化時のみ投入）**：`WM_SIZE`（最小化は`0, 0`）→`ResizeBackBufferCommand`、`RenderTarget::Resize`→`ResizeRenderTargetCommand`、Material変更→`SyncMaterialCommand`、Upload→`UploadMeshCommand` / `UploadTextureCommand`、Staticの変化→1フレーム1つの`SyncStaticRenderablesCommand`（[RenderWorld](RenderWorld.md#static-dirty集約と依存方向コールバック配線)）。空のTextureは背景Materialのプロパティとして`SyncMaterialCommand`に乗るため、専用のコマンドは持たない。
- **`RenderFramePacket`（値のみ・コピー0回）**：`frameNumber`、`totalTime`、`cameras`（背景Materialを含む）、`light`、`objects`（Dynamicの描画対象の配列）、`uiItems`。`objects`だけは`Clear`でも値を残し、変わった行だけを両方の枠へ書く。構造の詳細は[RenderWorld](RenderWorld.md#主要ヘッダ契約)に定める。

## リソース同期

CPU Asset（`AssetSystem::Finalize()`まで）と`GPUResourceStorage`（`std::unique_ptr`で`Finalize()`まで）のアドレス不変を前提に、**メインでCPU Assetポインタまで解決し、レンダーでGPUオブジェクトへ最終解決する**（将来のアンロードは状態管理＋遅延破棄で対応）。

| リソース | 同期方針 |
| --- | --- |
| Mesh | Asset登録時の後処理（[AssetSystem](../AssetSystem.md)）が`GraphicsSystem`のstatic窓口の`UploadMesh`を呼び、`const Mesh*`を`m_commands`へ投入（解放不要） |
| Texture | `UploadTexture`で画素所有者（`DirectX::ScratchImage`等）ごと投入し、Upload Heapコピー完了直後の`reset()`で即解放 |
| Material | `Material`の`m_dirty`と`static std::vector<Material*> s_dirtyMaterials`（`~Material()`で解除）で変更を集約し、`GraphicsSystem::Render()`先頭で`SyncMaterial`を積んでレンダー専有の`DXMaterial`（`shader`・定数バイト列・解決済み`const DXTexture*`配列）へ同期（`Material`は`GraphicsSystem`へ依存しない）。カメラの背景Materialも同じ経路で同期し、専用の通知は持たない |
| MaterialShader | ロード後不変のため読み取りのみ安全（MissingMaterialの設定も、レンダースレッドの起動後に行うためコマンド経路で渡す） |

`GraphicsSystem`はフレームの組み立てで`SceneSystem`と`AssetSystem`を読まない。描画に必要な値はECSのProcessとAsset側からの呼び出しで受け取る。

### 転送のまとめ送信

レンダースレッドは、フレーム先頭で実行する転送コマンドのコピー命令をすべて1つのCommandListへ記録し、`ExecuteCommandLists`と`Signal`を1フレーム1回にする。

- **記録と送信の分離**：コピー命令を記録する関数は`ID3D12GraphicsCommandList*`を受け取って記録だけを行い、送信とFenceの発行は1か所で行う。転送ごとにCommandListを借りる`UploadContextPool`は持たない。
- **Upload Heapの解放**：Fenceによる既存の遅延解放の仕組みを使う。
- **Copy Queueへの移行**：非同期ロードのためにCopy Queueを導入するときは、フレーム単位のまとめ方は作り直す（単位は「ロード要求ごと」などになる）。引き継ぐのは記録と送信の分離と遅延解放で、新たに必要になるのは、Copy QueueのFenceが届くまでAssetを描画に使わない完了の追跡と、使い始める前のDirect Queue側での状態遷移である。導入の時期と方式は非同期ロードの設計で決める。

### Descriptorと描画先の回収（段階導入）

Descriptorは積み増しだけで回収せず、`DX12Presentation`の描画先（`const RenderTarget*`キー）、`DX12Resources`の`DXMaterial`（Handleの`index`で引く配列）、`DX12Pipelines`のPSOキャッシュ（ShaderのHandleの`index`＋Pass番号のキー）は削除経路を持たない。描画先はゲーム用とSceneビュー用の固定2つで、Resizeは同じスロットを作り直すため、現状では枯渇もキーの再利用（ABA）も起きない。作成途中の失敗はFatalで終了するため、スロットを返さない経路もない。削除経路のない段階で回収の仕組みを作っても試験できないため、次のきっかけとなる機能と同時に導入する。

| きっかけ | 導入するもの |
| --- | --- |
| RenderTexture（動的な描画先）の導入 | RTV・DSV・SRVのフリーリスト、Fence完了を待つ遅延解放、描画先とShadowMapのキーをHandleにすることと削除経路 |
| Assetのアンロードの導入 | `AssetStorage`の`generation`の更新、`DXMaterial`とPSOの削除経路、遅延解放、`ViewStatsOverlay`のキー（`const RenderTarget*`）の修正 |

## EditorとImGuiマルチビューポート

`ThirdParty/Source/ImGui/`は無改造とし、Editor側の`EditorImGuiBackend`が`IOverlayHook`を実装する。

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
