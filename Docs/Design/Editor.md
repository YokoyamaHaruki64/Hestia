# Editor の UI と World 編集

## 対象と依存

`Editor|x64`でDear ImGui `v1.93.1-docking`を使う。Profilerのグラフは`ImDrawList`で自作し、ImPlotは使わない。公式Win32／Direct3D 12バックエンドも同じImGuiタグから取り込む。ヘッダーは`ThirdParty/Include/`、実装は`ThirdParty/Source/`に置き、Engine.dllでソースからビルドする。Development、Shipping、Testのビルド対象からは外す。Game.dllは既存のSDK境界を使う。 [外部依存の配置](../../ThirdParty/README.md)

メインウィンドウのクライアント領域上端に ImGui のツールバーを置き、その下のドックスペースに Performance、Hierarchy、Inspector、GameWindow、SceneWindow を表示する。パネルはメインウィンドウ内のドックやフロートに加えて、外部のネイティブウィンドウに切り離し、再ドックできる。Hierarchy、Inspector、SceneWindow は単一の `ECSWorld` を対象とする。ゲーム更新と World の編集範囲は Edit／Play に従う。 [Edit／Play](EditorPlayMode.md) ・ [公式 Docking ガイド](https://github.com/ocornut/imgui/wiki/Docking)

Asset Browser のフォルダツリー、グリッド、フォルダ移動とタイル操作は専用の設計にまとめる。 [Asset Browser の機能とレイアウト](Editor/AssetBrowser.md)

Material の Shader と Property は専用の MaterialEditor で編集する。 [Material Editor の設計](Editor/MaterialEditor.md)

外部のプロセスからの命令（シーンの切り替え、Play、Scriptの値の変更、Profilerの計測）は、UIと同じ入口で実行する。 [Editor のリモート操作](Editor/EditorRemote.md)（草案）

## 初期化と所有

Engine（Engine.dllの最上位のホスト）が`Editor`を生成して所有する。Editorの実装は`Engine/Source/Editor/`に置き、Editor構成でだけビルドする。Engineの`#if HESTIA_EDITOR`は、Editorの生成とフレームの中継に限る。Game.dllとGameRuntimeのHandleの所有者はEngineとし、EditorにはEngineの汎用の操作を非所有の参照として渡す。 [Edit／Playの責務の分担](EditorPlayMode.md#責務の分担)

### Editorの構成

`Editor`は次の部品をメンバーに持って組み立てる。`Editor`自身が持つのは、各パネル、ツールバー、ショートカット、Hierarchyの操作、アクティブなWindow、操作の実行キューとUndo／Redo履歴だけとする。各パネルは自身の操作対象を保持する。

| 部品 | 責務 |
| --- | --- |
| `EditorImGuiBackend` | `IOverlayHook`の実装。ImGuiとDX12／Win32バックエンドの初期化、UI用のshader-visible SRVヒープ、GameWindow・SceneWindowのSRVの更新（`UpdateViewSrv`）、マルチビューポートの関数差し替え、スレッド間の描画データのスナップショット、`RecordOverlay`／`PostExecuteOverlay`（`RecordMain`／`PostExecute`の本体） |
| `EditorFileActions` | 保存・名前を付けて保存・Scene／Materialを開く操作、Fileメニュー、未保存の確認、未保存の状態と保存要求 [未保存の変更と保存](#未保存の変更と保存) |
| `EditorSession` | Edit／Playの遷移と、Sceneの退避・復元の手順 [Edit／Play](EditorPlayMode.md) |
| `GameBuildController` | GameプロジェクトのMSBuildの探索・起動・完了確認と、ビルドを省略できるかの最新判定 [CompileとPlayの共通処理](EditorPlayMode.md#compile-と-play-の共通処理) |

各部品の終了処理はデストラクターに書き（RAII）、`Editor`は手で状態を戻す終了処理の羅列を持たない。初期化の失敗は回復せず`Fatal`で終了するため、途中まで初期化した状態の片付けも持たない。 [終了](#終了)

### 初期化の順序

1. App がメインの HWND を作り、既存の Engine API から Engine を初期化する。
2. EngineはGraphicsSystemを初期化した後、DeviceとDirect Queueを外部初期化へ貸す時間帯にEditorを生成する。`EditorImGuiBackend`はImGuiのコンテキストとUI用のshader-visible SRVヒープを所有する。Win32バックエンドにはメインHWND、DX12バックエンドにはDevice、Direct Queue、色ターゲット形式、同時フレーム数とSRVの確保・返却を渡す。Editorは`EditorImGuiBackend`を`IOverlayHook`として描画末尾に接続する。
3. ImGuiの`DockingEnable`と`ViewportsEnable`を有効にする。
4. EngineはEditorの生成の直後、AssetDB・ECS・起動Sceneの読み込みより前にレンダースレッドを起動する。以降のEditorはDeviceとQueueを直接使わず、`OverlayContext`で一時的に借りる。 [レンダースレッドの起動と初期化中の貸与](Graphics/RenderThread.md#スレッド境界ライフサイクル公開制限)
5. 初期化に失敗した場合は回復せず、失敗した場所で理由を付けて`Fatal`で終了する。

## レイアウトの保存

Editor のパネル配置は `GameRepository/ProjectSettings/EditorLayout.ini` に保存する。Engine は解決済みのゲームリポジトリを基準に保存先を渡し、Editor が `ProjectSettings` を作成して初回フレーム前に ImGui の `IniFilename` を設定する。ImGui は初回フレームに既存ファイルを読み込み、配置の変更後と通常終了時に自動保存する。初回起動時はパネルの既定配置を使う。

## 起動モードと描画領域

| ビルド構成 | 起動時のウィンドウ | ゲームの描画領域 |
| --- | --- | --- |
| Editor | タイトルバーと Win32 メニューのある最大化ウィンドウ | GameWindow の内側に収まる最大の 16:9 をゲームの描画・表示領域にする。ImGui はクライアント領域全体に描く |
| Development／Shipping | プライマリモニター全体のボーダーレスウィンドウ | クライアント領域全体を使う。既存の投影の縦方向の倍率を基準に、画面比率に応じて横方向を調整する |
| Test | 通常のウィンドウ | テストが指定するクライアント寸法を使う |

### ゲームの描画サイズと投影

`GraphicsSystem` は `static Vector2 GetScreenSize()` を公開し、現在適用されているゲームの描画サイズをピクセル単位で返す。SceneColor、Depth、ゲーム描画用 Viewport はこの寸法を使う。未初期化時の戻り値は `{0, 0}` とする。

- **Editor に接続した描画**。GameWindow は `ImGui::GetContentRegionAvail()` で得た領域に収まる 16:9 の表示矩形を求め、ピクセル単位の描画サイズが変わったときに更新を予約する。最初の表示サイズを取得するまでは 1600×900 を使い、GameWindow が畳まれている間は最後に適用したサイズを使う。
- **Development／Shipping、Test、および Editor が接続されていない描画**。クライアント領域の実寸をゲームの描画サイズとし、リサイズ時に更新する。

投影行列のアスペクト比は適用済みサイズの `width / height` から決める。ゲームカメラの投影行列の縦方向の倍率、Near、Far を維持して横方向を調整し、`GetProjection()` と実際のゲーム描画で同じ調整済みの行列を使う。 [GraphicsSystem](../../Engine/Source/Graphics/GraphicsSystem.cpp) ・ [Camera](../../Engine/Include/Graphics/Camera.h)

### ゲーム描画先のリサイズ

`static bool ResizeScreen(Vector2 size)` はゲームの描画サイズを変更する。幅・高さは正の整数ピクセルで指定し、無効な寸法や未初期化時は `false` を返す。現在の寸法と同じなら、GPU を待たずに成功を返す。

描画サイズが変わる場合は、Direct Queue の完了を待ち、SceneColor と Depth を作り直す。Descriptor スロットを再利用し、GameWindow 用の SRV とゲーム描画用 Viewport を新しい資源に合わせる。準備が成功した時点で `GetScreenSize()` が返す寸法を更新する。作成に失敗した場合は `false` を返す。リサイズ時は GPU 待ちと再作成による一時的なフレーム時間の増加を許容する。

GameWindow のサイズはゲーム映像の描画後に得られるため、Editor は最新のサイズを保持し、次フレームの通常更新前に `ResizeScreen` を呼ぶ。実行構成ではクライアント寸法の変更を同じタイミングで反映する。SwapChain の BackBuffer と RTV はメインウィンドウのクライアント実寸に合わせて更新する。Editor の GameWindow だけが変わった場合はゲーム描画先を更新し、BackBuffer はクライアント実寸を保つ。 [DX12 Presentation](../../Engine/Source/Graphics/DX12Presentation.cpp) ・ [DXGI ResizeBuffers](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-resizebuffers)

## GameWindow

`Editor`が`GameWindow`を所有し、`Editor::PrepareFrame`からゲーム描画のSRVを渡す。GameWindowは最初にメインのドックスペースに入り、内容領域に収まる16:9の整数ピクセル寸法を求めて中央に`ImGui::Image`を描く。ドック、フロート、切り離し、パネルのリサイズでは画像の表示矩形が変わる。パネルが畳まれている間はImageの描画を省く。

SceneColorはDX12Presentationが所有する。`EditorImGuiBackend`は`RecordMain`で`OverlayContext::GetColor`から最終SceneColorを受け取り、前回と異なるときだけUI用shader-visible heapの専用スロットへSRVを書き込む（`UpdateViewSrv`）。GameWindowはそのスロットのGPU SRVの値を`ImTextureID`として使う。メインと切り離し先が同じテクスチャとSRVスロットを借用するため、どちらの描画もGPUで完了するまで資源とスロットを保持する。SceneColorを再作成したら、GPU待機後に同じスロットへ新しいSRVを書き込む。 [公式DX12バックエンドのテクスチャ参照](../../ThirdParty/Source/ImGui/backends/imgui_impl_dx12.cpp#L461)

初版の対象は映像の表示とする。画像上の操作をゲーム入力へ渡す条件と、ゲーム映像内の座標への変換は [OpenDecisions](../OpenDecisions.md) の Editor 入力の検討に含める。

### ゲームカメラの提出

Editor構成ではGraphicsSystemによるゲームカメラの自動提出を止め、Editorが提出する。`GraphicsSystem`はゲームカメラを`CameraSubmission`の形で返す関数を1つ持ち、自動提出とEditorの両方がこれを使う。Editorは受け取った提出のアスペクト比を適用済みのゲーム描画サイズに合わせ、GameWindowが表示されているフレームだけ提出する。カメラ定数・クリアモード・名前を個別に取得する口は使わない。 [ゲームカメラの提出](Graphics/RenderThread.md#入出力モデルeditor依存の撤去)

ゲーム描画に使う有効なCameraは1つとし、複数ある場合は最後に処理されたCameraを採用する。GameWindowのツールバーでカメラを選ぶプルダウンは、複数カメラに対応するときに検討する。

## SceneWindow

`Editor`が`SceneWindow`を所有する。SceneWindowは専用カメラで現在のWorldを表示し、描画サイズはImGuiの内容領域に合わせる。描画サイズとカメラは`SceneWindow::Draw()`で更新し、次フレームのScene描画に渡す。Sceneビューは独自の背景を持たず、ゲームカメラの`CameraSubmission`から背景Materialと影の設定を借りる。Sceneビュー独自の設定が必要になったら追加し、その既定値をゲームカメラの設定にする。 [SceneWindowの設計](Editor/SceneWindow.md)

## Win32 メッセージ

メインウィンドウのメッセージは`Application::WindowProc` → `Engine::ProcessMessage` → `Editor::ProcessMessage`の順に渡す。Editorは`EditorImGuiBackend`が持つWin32バックエンドの処理結果を返す。バックエンドが処理済みであればEngineはその結果をAppに返し、それ以外は既存の入力処理を続ける。切り離し先のHWNDとそのメッセージは公式バックエンドが管理し、Appの既存メッセージループで配送する。

マウスとキーはImGuiに渡し、`WantCaptureMouse`／`WantCaptureKeyboard`に応じて`InputSystem::SetEditorCapture`で対応するゲーム入力を抑止する。`SetEditorCapture`の名前と意味は、[OpenDecisions](../OpenDecisions.md) のゲーム入力の抑止規則が決まった時点で決め直す。SceneWindowがカメラ操作を受けている間は、マウスとキーボードの両方をEditorがキャプチャする。入力先がEditorに移ったときは`InputSystem`の対象デバイスに残っている押下状態と差分を解消する。フォーカス通知はキャプチャ中も`InputSystem`に届くようにする。 [InputSystemの設計](InputSystem.md) ・ [Dear ImGuiの入力連携](https://github.com/ocornut/imgui/blob/v1.93.1-docking/docs/FAQ.md)

## 描画サイクル

UIの構築はメインスレッド、描画の記録はレンダースレッドで行う。両者は描画データのスナップショットで受け渡す。スレッド境界と記録順の詳細は [EditorとImGuiマルチビューポート](Graphics/RenderThread.md#editorとimguiマルチビューポート) に定める。

1. メインスレッドの`Editor::PrepareFrame`は、前フレームのGameWindow・SceneWindowの表示状態と現在の表示先HWNDから提出するビューを決め、ゲームカメラとSceneカメラをGraphicsSystemに提出する。メインが最小化されていても、切り離し先に表示中のビューは提出する。両方が非表示ならカメラを提出せず、表示可能なEditorパネルの描画へ進む。 [描画提出とビューごとの記録](RenderPass.md#描画提出とビューごとの記録)
2. 続けてImGuiのフレームを始め、各パネルを構築する。Hierarchyの選択は同じフレームのInspectorに表示し、PerformanceはProfilerのフレーム履歴を表示する。`ImGui::Render`と`UpdatePlatformWindows`の後、`EditorImGuiBackend`が全ビューポートの描画データを、`GraphicsSystem::GetWriteSlotIndex()`が返す今フレームのスロットへスナップショットとしてコピーする。
3. `GraphicsSystem::Render`がフレームをレンダースレッドへ渡す。レンダースレッドは描画提出からコマンドを一度組み立て、表示中のビューごとに描画先とカメラ定数を設定して記録する。出力は構成で切り替える。
   - **Editorあり**。描画した各ビューのColorを`PIXEL_SHADER_RESOURCE`に移し、メインが表示中ならBackBufferをクリアしてから`RecordMain`を呼ぶ。`EditorImGuiBackend`はビューのSRVを更新し、メインが表示中ならスナップショットのメインビューポートをBackBufferに描く。メインCommandListの送信後、`PostExecute`で切り離し先のビューポートを同じQueueに描画する。各ビューのColorはImGuiから参照できるよう`PIXEL_SHADER_RESOURCE`に保ち、それぞれの次の描画直前に`RENDER_TARGET`へ戻す。
   - **Editorなし**。ゲーム映像のSceneColorをBackBufferへコピーする。
   フレームフェンスはメインと切り離し先の描画送信より後にSignalし、メインウィンドウが表示中ならPresentする。 [公式Win32／DX12サンプル](https://github.com/ocornut/imgui/blob/v1.93.1-docking/examples/example_win32_directx12/main.cpp)
4. `GraphicsSystem::Render`が戻った後、EngineはEditorの操作キューを順に処理する。続いて既存の`GameRuntime::EndFrame`、`ECSSystem::EndFrame`、保存、Scene切り替えを実行する。保存とSceneを開く要求は`EditorFileActions`、Edit／Playの要求は`EditorSession`が処理する。Active変更に伴うScript通知はWorldの構成を変え得るため、すべてのパネルがWorldの参照を使い終わった後にコマンドを実行する。同じフレームに保存要求がある場合は、編集と`EndFrame`を経たWorldが保存対象となる。 [未保存の変更と保存](#未保存の変更と保存) ・ [SceneSystemのフレーム末尾処理](SceneSystem.md#フレーム末尾での処理) ・ [ScriptとEntityの寿命](GameRuntime/Script.md#entity-との寿命の同期)

## EditorWindow とフォーカス遷移

`EditorWindow` は Game、Scene、Hierarchy、Inspector、Asset Browser、Performance、Material Editor などのパネルの共通基底とする。`Editor` が具体型を所有し、共通基底は `EditorWindowKind` と `EditorWindowState` を持つ。各具体型が表示・入力と操作対象を担当する。Window の状態は、対象の有無や [Editor の Edit／Play](EditorPlayMode.md) とは独立して扱う。

| 状態 | 扱い |
| --- | --- |
| `None` | 通常表示。選択の強調と対象操作のショートカットを解除する |
| `SemiSelect` | 準選択。対象があれば弱く強調し、Inspector へ渡せる |
| `Select` | アクティブ。対象があれば強調表示し、その Window の操作を受け付ける |

`Editor` は ImGui のフォーカスから子領域を含めたアクティブ Window を確定する。同じ Window の子領域間を移動した場合は状態を継続する。フォーカスが別の Window へ移ったときは、前回の遷移で `SemiSelect` にした Window を `None` に戻し、今回の遷移元に表で決まる状態を、遷移先に `Select` を設定する。

### 遷移表

遷移表は `Editor.cpp` の `constexpr` 配列で定義する。遷移元と遷移先を Window の種別で照合し、上から最初に一致する行を使う。`ANY_WINDOW` は任意の種別に一致する。個別の組み合わせを扱う行は、共通の行より上に置く。

```cpp
struct WindowTransition
{
    std::optional<EditorWindowKind> from;
    std::optional<EditorWindowKind> to;
    EditorWindowState sourceState;
    bool clearHierarchySelection = false;
};

constexpr auto ANY_WINDOW = std::nullopt;

constexpr WindowTransition WINDOW_TRANSITIONS[] = {
    { ANY_WINDOW, EditorWindowKind::Inspector, EditorWindowState::SemiSelect },
    { ANY_WINDOW, EditorWindowKind::AssetBrowser, EditorWindowState::None, true },
    { ANY_WINDOW, ANY_WINDOW, EditorWindowState::None },
};
```

| 列 | 意味 |
| --- | --- |
| `from`／`to` | 遷移元と遷移先のWindowの種別。`ANY_WINDOW`は任意の種別に一致する |
| `sourceState` | 遷移元に設定する状態 |
| `clearHierarchySelection` | `true`の行では、遷移時にHierarchyの選択を解除する。Asset Browserへ移るとInspectorの表示対象がEntityから外れる |

| 移動 | 遷移後の状態 |
| --- | --- |
| Asset Browser → Inspector | Asset Browser は `SemiSelect`、Inspector は `Select` |
| 続けて Inspector → Hierarchy | Asset Browser と Inspector は `None`、Hierarchy は `Select` |
| Hierarchy → Asset Browser | Hierarchyは`None`になり選択を解除する。Asset Browserは`Select` |

対象を保持するか解除するかは各Windowが決める。Asset Browserは`SemiSelect`で対象を保持し、`None`で選択と入力中の名前を解除する。Hierarchyは`SemiSelect`と`None`のどちらでも選択を保ち、`None`では入力中の名前だけを取り消す。Hierarchyの選択は、上の表の`clearHierarchySelection`の行で解除する。Assetタイルを押してからドロップが確定するまでは、InspectorのEntity選択を保つためフォーカスの遷移を更新しない。Windowの対象に作用するショートカットは、アクティブWindowが`Select`で、有効な対象を持つときに受け付ける。 [Asset Browserの選択と操作](Editor/AssetBrowser.md#対象の選択とショートカット)

## ショートカット

`Editor::CheckShortcutKey()`にEditor操作のキー判定をまとめる。`Editor::PrepareFrame()`は各パネルを描画し、`UpdateWindowFocus()`でフォーカスを確定した後、`ImGui::Render()`の前に一度だけ呼ぶ。既存のF2、Delete、Undo／Redoのキー判定もここに置く。新しいショートカットを追加するときはキーと配送条件を加え、メニューやボタンと共通の操作関数を呼ぶ。操作の実行条件、対象の照合、保存の予約、コマンドの発行は呼び出した関数が担当する。

キーの取得には ImGui の入力を使う。現行の `InputSystem` は Editor がキャプチャしている間のキーボード入力をゲーム側へ渡さない。保存と Undo／Redo は Editor 全体の操作として `ImGui::Shortcut()` のグローバルルートで受け取る。パネル固有のキーは確定したフォーカスを基準に配送する。文字入力中は入力欄の Undo／Redo、Copy／Paste、Delete を優先する。 [ゲーム入力の抑止](#win32-メッセージ) ・ [InputSystem のキーボード処理](../../Engine/Source/Input/InputSystem.cpp)

| キー | 呼び出す操作 | 配送先 |
| --- | --- | --- |
| `Ctrl+S` | `Save()` | Editor 全体 |
| `Ctrl+Shift+S` | `SaveSceneAs()` | Editor 全体 |
| `Ctrl+Z` | Undo | Editor 全体 |
| `Ctrl+Y`／`Ctrl+Shift+Z` | Redo | Editor 全体 |
| `F2` | Rename | Asset Browser |
| `Delete` | Delete | アクティブな Hierarchy または Asset Browser |
| `Ctrl+C` | Copy | アクティブな Hierarchy |
| `Ctrl+V` | Paste | アクティブな Hierarchy |

保存のキー判定は次のように分ける。各操作関数が現在のモードと保存要求を扱う。

```cpp
if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S, ImGuiInputFlags_RouteGlobal))
    SaveSceneAs();
else if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal))
    Save();
```

## Hierarchy と Inspector

Hierarchy は選択した Entity の `EntityHandle` を保持し、Inspector はその Handle を使う。Entity や Component への参照はそのフレームの読み取り中だけ借用する。描画前に選択の生存と世代を確認し、破棄予約済みの対象は選択から外す。 [ECS の設計](ECS.md)

Hierarchy の右クリックメニュー、Delete と Copy／Paste のショートカット、階層を取得・構築する関数は [Hierarchy の Entity 操作](Editor/Hierarchy.md) に定める。

- **Hierarchy** は現在のScene名と親子ツリーを表示する。親子の読み取りは`EntityHierarchy`だけを使い、`EntityHierarchy::CollectRoots`でルートを収集する。ルートはHandleのインデックス順、展開した子は`EntityHierarchy::GetChildren`の順に表示する。親の変更は3Dなら`TransformProcess::SetParent`、UIなら`UITransformProcess::SetParent`を通す。非Activeは薄く表示し、破棄予約済みは表示対象から除く。行クリックで単一選択、余白クリックで解除し、展開矢印は開閉を担当する。行のImGui IDは表示名から独立させ、Handleのインデックスと世代を使う。 [Transformの親子関係](Transform.md#transformhierarchy) ・ [Dear ImGuiのID Stack](https://github.com/ocornut/imgui/blob/v1.93.1-docking/docs/FAQ.md)
- **Inspector** は選択中の Entity の共通項目、Archetype に一致する Process のセクション、Script を表示する。項目の定義、描画、編集の契約は [Process 単位の Inspector](Editor/Inspector.md) に定める。

Component と Script の Material 参照欄では、設定済みの参照を開く操作を `Editor::OpenMaterial(AssetGuid)` に渡す。参照の差し替えは従来どおり Inspector のフィールド操作で行う。 [Material Editor の開き方](Editor/MaterialEditor.md#開き方とフォーカス)

### Hierarchy への Prefab ドロップ

Asset Browser から `.prefab` をドロップすると、Hierarchy はペイロードの GUID を AssetDB で照合する。`AssetType::Prefab` に一致したら `InstantiatePrefabCmd(prefabGuid, parent)` を発行する。 [ウィンドウ間の Asset ドロップ](Editor/AssetBrowser.md#ウィンドウ間の-asset-ドロップ)

| ドロップ先 | 配置 |
| --- | --- |
| Scene Root またはツリーの余白 | Scene のルートに追加する |
| Entity の行 | その Entity の子に追加し、Prefab に保存された Local TRS を使う |

コマンドは描画後にSerializeのPrefab展開で展開し、生成したルートのHandleを保持する。Undoはこの配置で生成した階層を配下ごと削除し、Redoは同じドロップ先へ再展開する。親を指定した場合は実行時に親を照合する。Edit中の適用・Undo・Redoが成功したらSceneを未保存にする。 [Prefabの展開](Serialize/ComponentSerialization.md) ・ [再展開後のEntityHandle](#再展開後の-entityhandle)

### Process と Script の追加

選択中の Entity を Inspector で編集できるとき、末尾に `Add Process` と `Add Script` を並べる。各ボタンは検索欄付きのポップアップを開く。検索欄は上に固定し、候補一覧だけをスクロールさせる。検索は名前の部分一致で、英字の大文字・小文字を区別しない。ポップアップの描画は共用し、候補と発行するコマンドをボタンごとに切り替える。

| 操作 | 候補と発行するコマンド |
| --- | --- |
| Add Process | 名前付きで登録した Process を候補とする。Inspector は表示名と `ProcessHandle` を取得し、選択すると `AddProcessCmd(entity, processHandle)` を発行する |
| Add Script | GameRuntime に登録されたクラス名と GUID を照会する。候補の選択と、Asset Browser から `Add Script` 欄への Script のドロップは、同じ `AddScriptCmd(entity, scriptGuid)` を発行する |

`AddProcessCmd`はECSの`AddProcess(entity, process)`で、不足している要求Componentを追加する。要求が揃っていれば変更なしとする。Undoはこの操作で追加したComponentだけを取り除き、Redoは再追加する。既存Componentの値は維持し、保存はSceneのComponent構成に従う。 [Processと構造変更](ECS.md#process-と構造変更)

追加の可否は適用時の ECS の契約に従う。例えば 3D Entity に `UITransform` を追加する要求は座標系の制約で拒否される。用途に合う Process の組み合わせは利用者が選ぶ。UI 用 Entity を所定の構成で作る場合は `CreateCanvas()` などの専用の生成経路を使う。 [UI Entity の生成と構成](UI/README.md#entity-の生成と-component)

`AddScriptCmd` は既存の `AttachSceneScript` で Script の実体を追加する。同じ Entity への同じ Script の重複を防ぐ。Undo は GUID で Script を個別に解除し、Redo は再アタッチする。GameRuntime 側には登録候補の照会と、既存の個別解除を GUID で呼ぶ入口を用意する。Edit 中は Script のライフサイクルコールバックを呼ばない。 [Script の設計](GameRuntime/Script.md) ・ [Script の保存](Serialize/ScriptSerialization.md)

### Process と Script の削除

Edit中はProcessとScriptの見出しを右クリックして`Remove`を選べる。折りたたんだ見出しも対象にする。Processは必須Componentと現在一致する他のProcessの要求を残す。削除できるComponentがなく対象Processに一致し続ける場合は、項目を無効にして理由を表示する。変更は描画後に適用し、削除するComponentをコピーしてUndoで元の値を復元する。コピーできないComponentの削除も理由を表示して無効にする。削除可否の判定（`GetProcessRemoval`）とComponentの退避・除去・復元（`CaptureComponents`／`RemoveComponents`／`RestoreComponents`）には、Editorの名前を持たず全構成で公開するECSの操作を使う。 [ECSの公開操作](ECS.md)

Script は選択 Entity へのアタッチを解除する。Undo は同じ GUID で再度アタッチし、削除前に取得した全フィールドを追加確定前に書き戻す。

両方のコマンドを Editor の共通履歴に積む。Edit 中の適用・Undo・Redo で Scene に変更があった場合は、未保存状態を更新する。 [未保存の変更と保存](#未保存の変更と保存)

## SettingsWindow

設定パネル（`SettingsWindow`）とツールバーの`Settings`ボタンは持たない。唯一の内容だった`Scene Settings`タブを撤去し、表示するものがなくなったため、ウィンドウとボタンも撤去した。ProjectSettingsなど設定する対象ができた時点で、設定の単位をタブで切り替えるパネルとして作り直す。

SceneごとのSky設定は持たない。`Scene Settings`タブとSkyのMaterial・Textureを設定するUndoコマンドは、`SceneSettings`とともに撤去した。背景はゲームカメラの背景Materialとして指定し、CameraのInspectorで編集する。SkyのTextureは背景MaterialのプロパティとしてMaterial Editorで設定する。 [ゲームカメラの提出](#ゲームカメラの提出) ・ [Material Editor](Editor/MaterialEditor.md)

## 編集コマンド

World や Asset を変更する各コマンドは `IEditorCommand` を継承する。公開する操作は初回の `Execute`、変更前に戻す `Undo`、記録した変更を再適用する `Redo` とする。各操作は実行時に対象と値を確認し、適用、変更なし、適用拒否、失効のいずれかを返す。Editor のキューと履歴はコマンドを `std::unique_ptr<IEditorCommand>` で所有する。`Enqueue` は実行を予約し、描画後に `Execute` が適用を返したコマンドのうち、`CanUndo()` が `true` のものを Undo スタックに積む。

`IEditorCommand` の `virtual bool CanUndo() const noexcept` は既定で `true` を返す。一回限りの操作は、この関数をオーバーライドして `false` を返す。このコマンドの実行後も既存の Undo／Redo 履歴を維持する。 [Asset の削除](Editor/AssetBrowser.md#asset-とフォルダの削除) ・ [外部ドロップの実行履歴](Editor/AssetBrowser.md#実行履歴)

### Component フィールド設定

Component のフィールド設定は、Inspector のプロパティに登録したアクセス操作を使う共通コマンドで行う。読み書きするフィールドは Editor の項目定義で決まり、変更前後の値を型付きで保持する。Hierarchy の改名も Inspector の共通欄と同じ `Name` の編集を使う。 [Inspector の編集と履歴](Editor/Inspector.md#編集と履歴)

共通欄の `Name` と `Tag` は文字列、`Layer` は 32 ビットのビットマスクとして扱う。タグ名は自由入力とし、空文字列で解除する。 [タグの契約](GameRuntime/World.md#world-の操作)

### Entity の Active 設定

Activeは`SetEntityActiveCmd(EntityHandle entity, bool active)`で扱う。実行時に`ECSSystem::IsLive`でEntityの生存を確認し、`ECSSystem::IsActive`で現在値を読み、`ECSSystem::SetActive`で適用する。変更前後の値を持ち、Componentフィールド設定と同じ実行キューとUndo／Redo履歴に入る。 [Entityのフラグ](../../Engine/Include/ECS/Entity.h) ・ [ECSSystem](../../Engine/Include/ECS/ECSSystem.h)

### ラムダで実装するコマンド

`LambdaEditorCommand(execute, undo, redo)` は操作ごとのラムダ 3 つを所有する `IEditorCommand` の実装で、他のコマンドと同じ `Enqueue` に渡す。各公開操作は対応するラムダを直接呼ぶ。対象が必要な場合は都度 Handle を解決し、Undo／Redo 時は変更対象が履歴の想定どおりか確認する。複数項目をまとめる場合は事前に対象と値を検証し、失敗しても部分変更が残らないようにする。

### 履歴と入力

- `Execute` が適用を返し、`CanUndo()` が `true` のコマンドを Undo 履歴に追加し、Redo 履歴を消去する。Undo／Redo が成功したときは、実行した 1 件を反対側の履歴に移す。
- 数値ドラッグは変更があったフレームごとに適用し、同じ入力操作・対象 Handle・フィールドの連続更新を履歴 1 件にまとめる。最初の成功で変更前の値を保存し、以降は同じコマンドの変更後の値だけを更新する。入力の終了、選択の変更、別の履歴操作でこのまとまりを確定する。
- Undo では現在値がコマンドの変更後、Redo では変更前と一致するときに適用する。値の一致判定は編集対象の値型に従い、回転は Quaternion の符号違いと正規化による丸めを考慮する。再展開後の Handle 解決を含めても対象の Entity や Component を取得できない場合や、Script が同じフィールドを書き換えた場合は、その 1 件を失効として取り除き、理由を表示する。同じ要求で次の履歴は実行しない。ドラッグ中に競合した場合も、その入力操作の追加更新を止める。
- Active の Undo／Redo は通常の `OnEnable`／`OnDisable` 通知を伴う。履歴が復元するのは Active の値で、通知先の Script がすでに行った処理の巻き戻しは含まない。 [Script のコールバック](GameRuntime/Script.md#コールバック)
- Scene の再構築が完了したときに、Engine は同じパスの再ロードも含めて Editor の選択・入力途中の値・実行キュー・履歴をリセットする。解除の基準はパスの変化ではなく World の再構築完了とする。 [Scene の切り替え](SceneSystem.md#切り替え)
- Editor が実行キューと Undo／Redo 履歴を一組所有する。各パネルのボタンと Editor 全体のショートカットは、同じキューに Undo／Redo の要求を積む。操作対象はアクティブパネルの選択にかかわらず、共通履歴の先頭から決まる。

### 再展開後の EntityHandle

`EditorCommandHistory` は、同じ履歴上の Entity が作り直されたときに参照を更新できるよう、`EntityHandle → NextHandle` の対応表を持つ。Prefab の再展開と Hierarchy の作成・複製・貼り付け・削除の復元で共用する。 [Hierarchy のコマンドと履歴](Editor/Hierarchy.md#コマンドと履歴)

1. コマンドは後で復元する階層を削除する前に、ルートと全子孫の Handle を登録する。登録時の `NextHandle` は無効値とする。
2. 階層を再生成したら、再生成前と階層内の同じ位置にある Entity を対応づけ、旧 Handle の `NextHandle` に新 Handle を入れる。Prefab 配置・作成・複製・貼り付けは Redo、削除は Undo で対応を更新する。
3. Entityを参照するコマンドは、Undo／Redoでその操作に必要なHandleを解決する。`ECSSystem::IsLive(handle)`が`false`なら対応表を引き、再生成を繰り返した場合は生存しているHandleに到達するまで`NextHandle`をたどる。解決できたらコマンドが保持するHandleを更新して実行する。解決先がなければ既存の失効扱いとする。

親子変更などで複数のEntityを参照するコマンドは、それぞれのHandleを解決する。ルート指定の空の親Handleはそのまま使う。生存確認はSlotの世代と状態を照合する、全構成で公開の`IsLive()`を使う。Handleの発行規則とSceneの保存形式は既存の契約に従う。 [EntityHandleの定義](../../Engine/Include/API/EntityHandle.h) ・ [生存確認の実装](../../Engine/Source/ECS/ECSSystem.cpp)

対応表は `EditorCommandHistory::Reset()` で履歴と一緒にクリアする。Scene の切り替え・再読み込み、Play／Stop に伴う World の再構築、Editor の終了では既存のリセット経路を使う。保存時や、新規編集で Redo スタックだけを消すときは対応表を保持する。

## 未保存の変更と保存

保存とファイル操作は`EditorFileActions`が担当し、Sceneの未保存フラグと、未保存のAsset GUIDの集合を持つ。初版のAsset保存対象はMaterialとする。編集コマンドのExecute／Undo／Redoで実際に保存対象が変わったとき、Sceneの変更はEditorの`MarkSceneDirty()`、Assetの変更は`MarkAssetDirty(guid)`を呼び、Editorは`EditorFileActions`へ伝える。同じGUIDの編集は集合の一件にまとまる。Sceneのフラグは初回保存前から使え、ComponentとScriptのフィールドはSceneに含めて保存する。

| 操作 | 処理 |
| --- | --- |
| `Save()` | `File > Save` と `Ctrl+S` の共通入口。Edit 中に `SaveScene()` を行い、成功後に `SaveAsset()` を行う。Play 開始前もこの入口を使う |
| `SaveSceneAs()` | `File > Save Scene As…` と `Ctrl+Shift+S` の共通入口。保存ダイアログで選んだパスに `SaveScene(path)` で書き出し、成功後に `SaveAsset()` を行う。別名保存後も現在の Scene は元の GUID を使う |
| `SaveScene()` | SceneSystem の保存経路を使う。通常保存は現在の Scene のパスを使い、未設定ならダイアログを開く。別名保存では指定されたパスを使う |
| `SaveAsset()` | 未保存の GUID を順に `AssetSystem::Save(guid)` に渡す。成功した GUID を集合から外し、失敗した GUID は次の保存に残す |

書き出しは描画後にEditorコマンド、Script、ECSの変更が反映された状態で行う。Sceneの書き出しが成功してからAssetを保存する。保存先の選択をキャンセルした場合は、その操作の保存要求を取り消す。通常保存でSceneの書き出しに成功したら、Sceneの未保存フラグを解除する。別ファイルへの別名保存では現在のSceneの未保存状態を維持する。Scene・Materialの書き出しの失敗からは回復する。`Error`を記録してその保存操作を失敗として返し、失敗した項目を未保存のまま残してEditorは動作を続ける。保存操作はUndo／Redo履歴の外で扱う。 [Sceneの保存と別名保存](SceneSystem.md#guid-とパスの要求) ・ [Play開始時の保存](EditorPlayMode.md#compile-と-play-の共通処理) ・ [GUID指定のAsset保存](AssetSystem.md#guid-で編集中の-asset-を保存)

Material を改名・移動した場合は同じ GUID で追跡する。Asset やフォルダの削除で AssetDB から登録を外した Material は未保存集合から除き、開いていれば MaterialEditor の対象を解除する。Scene の切り替えや MaterialEditor の開閉をまたいで、未保存の Material を追跡する。 [Asset Browser の削除](Editor/AssetBrowser.md#asset-とフォルダの削除)

別の Scene を開くとき、現在の Scene に未保存の変更があれば「保存／破棄／キャンセル」を確認する。保存を選んだ場合は Scene の保存成功後に切り替える。Editor を閉じるときは Scene と未保存の Material を確認し、保存を選んだ場合は Save の成功後に終了する。保存先ダイアログのキャンセルや書き込み失敗時は、進行中の切り替えまたは終了を取り消す。

## 初版の確認項目

- GameWindow をリサイズ、ドック、切り離ししても、ゲーム映像は 16:9 のまま表示される。サイズ変更後は、`GetScreenSize()`、SceneColor の実寸、投影行列のアスペクト比が一致し、切り離し先からも再作成した SceneColor を参照できる。
- GameWindow と SceneWindow を別の比率で表示し、それぞれのカメラの映像を確認できる。SceneWindow での操作確認は [SceneWindow の初版の確認項目](Editor/SceneWindow.md#初版の確認項目) に定める。
- Development／Shipping はモニター全体を使い、SceneColor から BackBuffer への既存のコピー経路で表示できる。
- 同名の Entity を区別し、非 Active の Entity も選択できる。対象の破棄予約と同じ Scene の再ロードで選択が解除される。
- Asset Browser または Hierarchy から Inspector に移ると、選択元は `SemiSelect` で対象を保持する。次に別の選択元へ移ると、前回の準選択とハイライトを解除する。対象を持たないアクティブ Window も `Select` になり、対象操作は発行しない。
- Asset Browserへ移るとHierarchyの選択が解除される。AssetタイルをInspectorの欄へドラッグしている間は、InspectorのEntity選択が保たれる。
- Entity を切り替えると、Inspector の Process セクションと値が切り替わる。詳細は [Inspector の実装時の確認項目](Editor/Inspector.md#実装時の確認項目) に定める。
- 名前と Transform の Local TRS、Active を同じ履歴で順に Undo／Redo できる。数値ドラッグの複数フレーム分が履歴 1 件になる。Undo 後に新しい編集を Undo 履歴へ積むと、Redo 履歴が消える。
- 履歴の対象 Component を外した場合は、その履歴が失効する。
- Script が書き換えた値や、再利用された Entity Slot の値を古いコマンドが上書きしない。失効は 1 回につき履歴 1 件を処理する。
- ラムダを使ったコマンドを同じキューから実行し、Undo／Redo できる。編集・Undo・Redo と同一フレームの保存に、それぞれの結果が含まれる。
- Inspector や Asset Browser で編集した後に別のパネルへ移っても、Editor 全体の Undo／Redo は共通履歴を操作する。文字入力中は入力欄の Undo／Redo を優先する。
- Prefab をルートと既存 Entity の子の両方に配置できる。子への配置は Prefab の Local TRS を維持する。Prefab 配置と子 Entity の編集を順に Undo／Redo すると、再展開後の子に編集結果が戻る。履歴をリセットすると Handle の対応表も空になる。
- Hierarchy の作成・改名・複製・削除と、復元後の Entity に対する Undo／Redo は [Hierarchy の確認項目](Editor/Hierarchy.md#確認項目) に定める。
- Process と Script の候補は別のポップアップに表示され、英字の大小を区別せず名前の一部で絞り込める。Add Process の Undo で元からあった Component の値が残る。Script は候補選択と D&D の両方で追加でき、Undo でその Script だけを解除できる。
- Scene と複数の Material を `Save` で書き出し、成功した項目だけ未保存状態を解除する。保存先の選択をキャンセルした場合や書き出しに失敗した場合は、Play への移行を止める。
- `Ctrl+S` と `Ctrl+Shift+S` が対応するメニュー操作と同じ結果になる。別名保存では現在の Scene を維持し、未保存 Asset を書き出す。ドックしたパネルと切り離したパネルの両方から操作できる。
- 未保存の Scene を開き直すときと、未保存の Scene または Material がある状態で終了するときに、保存・破棄・キャンセルを選べる。
- ドック中と切り離し中にパネルを操作できる。Editor へのマウス・キー入力がゲーム操作に伝わらず、入力先を切り替えた後も押下状態が残らない。

## 終了

EngineはGraphicsSystemの新規描画を止めてDirect Queueの処理完了を待ち、Overlayフックの接続を外してからEditorを破棄する。Editorは手で戻す終了処理を持たず、各部品のデストラクターで後始末する。ImGuiの終了順は`EditorImGuiBackend`のデストラクターに書き、切り離しウィンドウの破棄を含むDX12バックエンドの終了 → プラットフォーム関数の差し替えの復元 → Win32バックエンドの終了 → ImGuiコンテキストの破棄 → GameWindowとSceneWindowのSRVを含むUI用SRVヒープの解放の順に行う。その後でGraphicsSystemが各ビューの描画先やDeviceを解放し、AppがメインHWNDを破棄する。レンダースレッドの停止を含む終了順の全体は [RenderThread](Graphics/RenderThread.md#スレッド境界ライフサイクル公開制限) に従う。

Performance パネルを使った CPU 計測の追加設計は [Profiler](Profiler.md) に定める。
