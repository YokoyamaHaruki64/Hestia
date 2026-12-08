# Editor の UI と World 編集

## 対象と依存

`Editor|x64` で Dear ImGui `v1.93.1-docking` と ImPlot `v1.1` を使う。公式 Win32／Direct3D 12 バックエンドも同じ ImGui タグから取り込む。ヘッダーは `ThirdParty/Include/`、実装は `ThirdParty/Source/` に置き、Engine.dll でソースからビルドする。Development、Shipping、Test のビルド対象からは外す。Game.dll は既存の SDK 境界を使う。 [外部依存の配置](../../ThirdParty/README.md)

メインウィンドウのクライアント領域上端に ImGui のツールバーを置き、その下のドックスペースに Performance、Hierarchy、Inspector、GameWindow、SceneWindow を表示する。パネルはメインウィンドウ内のドックやフロートに加えて、外部のネイティブウィンドウに切り離し、再ドックできる。Hierarchy、Inspector、SceneWindow は単一の `ECSWorld` を対象とする。ゲーム更新と World の編集範囲は Edit／Play に従う。 [Edit／Play](EditorPlayMode.md) ・ [公式 Docking ガイド](https://github.com/ocornut/imgui/wiki/Docking)

Asset Browser のフォルダツリー、グリッド、フォルダ移動とタイル操作は専用の設計にまとめる。 [Asset Browser の機能とレイアウト](Editor/AssetBrowser.md)

Material の Shader と Property は専用の MaterialEditor で編集する。 [Material Editor の設計](Editor/MaterialEditor.md)

## 初期化と所有

1. App がメインの HWND を作り、既存の Engine API から Engine を初期化する。
2. Engine が `Editor` を所有する。`Editor` は各パネル、アクティブな Window、操作の実行キューと Undo／Redo 履歴を管理する。各パネルは自身の操作対象を保持する。
3. Engine は Editor を GraphicsSystem に渡す。DX12Backend は Device、Direct Queue、描画ターゲット、フレーム資源を揃えた後で Editor の初期化を呼び、描画と終了処理の間だけ借用する。Editor は ImGui／ImPlot のコンテキストと UI 用の shader-visible SRV ヒープを所有する。Win32 バックエンドにはメイン HWND、DX12 バックエンドには Device、Direct Queue、色ターゲット形式、同時フレーム数と SRV の確保・返却を渡す。
4. ImGui の `DockingEnable` と `ViewportsEnable` を有効にする。初期化に失敗した場合は確保済みの UI 資源を解放し、DX12Backend の初期化を失敗させる。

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

`Editor` が `GameWindow` を所有し、`Editor::Render` からゲーム描画の SRV を渡す。GameWindow は最初にメインのドックスペースに入り、内容領域に収まる 16:9 の整数ピクセル寸法を求めて中央に `ImGui::Image` を描く。ドック、フロート、切り離し、パネルのリサイズでは画像の表示矩形が変わる。パネルが畳まれている間は Image の描画を省く。

SceneColor は DX12Presentation が所有する。Editor は最終 SceneColor の SRV を UI 用 shader-visible heap の専用スロットに作る。DX12Backend は対応する GPU Descriptor Handle を保持し、DX12Frames はフレームの最後にそれを `Editor::Render` に渡す。GameWindow は GPU SRV の値を `ImTextureID` として使う。メインと切り離し先が同じテクスチャと SRV スロットを借用するため、どちらの描画も GPU で完了するまで資源とスロットを保持する。SceneColor を再作成したら、GPU 待機後に同じスロットへ新しい SRV を書き込む。 [公式 DX12 バックエンドのテクスチャ参照](../../ThirdParty/Source/ImGui/backends/imgui_impl_dx12.cpp#L461)

初版の対象は映像の表示とする。画像上の操作をゲーム入力へ渡す条件と、ゲーム映像内の座標への変換は [OpenDecisions](../OpenDecisions.md) の Editor 入力の検討に含める。

## SceneWindow

`Editor` が `SceneWindow` を所有する。SceneWindow は専用カメラで現在の World を表示し、描画サイズは ImGui の内容領域に合わせる。描画サイズとカメラは `SceneWindow::Draw()` で更新し、次フレームの Scene 描画に渡す。 [SceneWindow の設計](Editor/SceneWindow.md)

## Win32 メッセージ

メインウィンドウのメッセージは `Application::WindowProc` → `Engine::ProcessMessage` → `Editor::ProcessMessage` の順に渡す。Editor は Win32 バックエンドの処理結果を返す。バックエンドが処理済みであれば Engine はその結果を App に返し、それ以外は既存の入力処理を続ける。切り離し先の HWND とそのメッセージは公式バックエンドが管理し、App の既存メッセージループで配送する。

マウスとキーは ImGui に渡し、`WantCaptureMouse`／`WantCaptureKeyboard` で対応するゲーム入力を抑止する。SceneWindow がカメラ操作を受けている間は、マウスとキーボードの両方を Editor がキャプチャする。入力先が Editor に移ったときは `InputSystem` の対象デバイスに残っている押下状態と差分を解消する。フォーカス通知はキャプチャ中も `InputSystem` に届くようにする。 [InputSystem の設計](InputSystem.md) ・ [Dear ImGui の入力連携](https://github.com/ocornut/imgui/blob/v1.93.1-docking/docs/FAQ.md)

## 描画サイクル

1. `GraphicsSystem::Render` はフレームを開始する。Editor 構成では前フレームの GameWindow・SceneWindow の表示状態と現在の表示先 HWND で描画対象を決める。メインが最小化されていても、切り離し先に表示中のビューは描画する。`DX12Backend::Draw` は描画提出からコマンドを一度組み立て、表示中のビューごとに描画先とカメラ定数を設定して記録する。両方が非表示なら、そのフレームの描画提出を破棄し、表示可能な Editor パネルの描画へ進む。 [描画提出とビューごとの記録](RenderPass.md#描画提出とビューごとの記録)
2. `DX12Frames::EndDraw` で、`HESTIA_EDITOR` の分岐により 3D 描画後の出力を切り替える。
   - **Editor あり**。描画した各ビューの Color を `PIXEL_SHADER_RESOURCE` に移す。メインが表示中なら BackBuffer を `PRESENT` から `RENDER_TARGET` に移してクリアする。`Editor::Render` は DX12／Win32 と ImGui のフレームを始め、GameWindow と SceneWindow に対応する SRV を渡して各パネルを構築する。Hierarchy の選択は同じフレームの Inspector に表示し、Performance は Profiler のフレーム履歴を表示する。メインが表示中なら `ImGui::Render` 後に UI 用ヒープをバインドして DrawData を BackBuffer に描き、BackBuffer を `PRESENT` に戻す。
   - **Editor なし**。`RecordBackBufferCopy` でゲーム映像の SceneColor を BackBuffer へコピーする。
3. 主コマンドリストを Direct Queue に送信する。Editor がある場合は、その後に `UpdatePlatformWindows` と `RenderPlatformWindowsDefault` で切り離し先の描画を同じ Queue に送る。各ビューの Color は ImGui から参照できるよう `PIXEL_SHADER_RESOURCE` に保ち、それぞれの次の描画直前に `RENDER_TARGET` へ戻す。フレームフェンスはメインと切り離し先の描画送信より後に Signal し、メインウィンドウが表示中なら Present する。 [公式 Win32／DX12 サンプル](https://github.com/ocornut/imgui/blob/v1.93.1-docking/examples/example_win32_directx12/main.cpp)
4. `GraphicsSystem::Render` が戻った後、Engine は Editor の操作キューを順に処理する。続いて既存の `GameRuntime::EndFrame`、`ECSSystem::EndFrame`、保存、Scene 切り替えを実行する。Active 変更に伴う Script 通知は World の構成を変え得るため、すべてのパネルが World の参照を使い終わった後にコマンドを実行する。同じフレームに保存要求がある場合は、編集と `EndFrame` を経た World が保存対象となる。 [未保存の変更と保存](#未保存の変更と保存) ・ [SceneSystem のフレーム末尾処理](SceneSystem.md#フレーム末尾での処理) ・ [Script と Entity の寿命](GameRuntime/Script.md#entity-との寿命の同期)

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
    std::optional<EditorWindowKind> m_from;
    std::optional<EditorWindowKind> m_to;
    EditorWindowState m_sourceState;
};

constexpr auto ANY_WINDOW = std::nullopt;

constexpr WindowTransition WINDOW_TRANSITIONS[] = {
    { ANY_WINDOW, EditorWindowKind::Inspector, EditorWindowState::SemiSelect },
    { ANY_WINDOW, ANY_WINDOW, EditorWindowState::None },
};
```

| 移動 | 遷移後の状態 |
| --- | --- |
| Asset Browser → Inspector | Asset Browser は `SemiSelect`、Inspector は `Select` |
| 続けて Inspector → Hierarchy | Asset Browser と Inspector は `None`、Hierarchy は `Select` |

対象を保持するか解除するかは各 Window が決める。Hierarchy と Asset Browser は `SemiSelect` で対象を保持し、`None` で選択を解除する。Window の対象に作用するショートカットは、アクティブ Window が `Select` で、有効な対象を持つときに受け付ける。 [Asset Browser の選択と操作](Editor/AssetBrowser.md#対象の選択とショートカット)

## ショートカット

`Editor::CheckShortcutKey()` に Editor 操作のキー判定をまとめる。`Editor::Render()` は各パネルを描画し、`UpdateWindowFocus()` でフォーカスを確定した後、`ImGui::Render()` の前に一度だけ呼ぶ。既存の F2、Delete、Undo／Redo のキー判定もここに置く。新しいショートカットを追加するときはキーと配送条件を加え、メニューやボタンと共通の操作関数を呼ぶ。操作の実行条件、対象の照合、保存の予約、コマンドの発行は呼び出した関数が担当する。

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

- **Hierarchy** は現在の Scene 名と親子ツリーを表示する。`TransformHierarchy` の Archetype クエリでルートを収集し、ルートは Handle のインデックス順、展開した子は `m_children` の順に表示する。非 Active は薄く表示し、破棄予約済みは表示対象から除く。行クリックで単一選択、余白クリックで解除し、展開矢印は開閉を担当する。行の ImGui ID は表示名から独立させ、Handle のインデックスと世代を使う。 [Transform の親子関係](Transform.md#transformhierarchy) ・ [Dear ImGui の ID Stack](https://github.com/ocornut/imgui/blob/v1.93.1-docking/docs/FAQ.md)
- **Inspector** は選択中の Entity の Active と、その Entity が持つ Component を表示する。Component は `ArchetypeSignature::m_types` の順、フィールドは `ComponentInfo::serializeFields` の配列順とする。将来、表示順を設定できるようにする段階で、Editor 側が `ComponentTypeId` と登録時のフィールドインデックスを持って並べ替える。

Component と Script の Material 参照欄では、設定済みの参照を開く操作を `Editor::OpenMaterial(AssetGuid)` に渡す。参照の差し替えは従来どおり Inspector のフィールド操作で行う。 [Material Editor の開き方](Editor/MaterialEditor.md#開き方とフォーカス)

### Hierarchy への Prefab ドロップ

Asset Browser から `.prefab` をドロップすると、Hierarchy はペイロードの GUID を AssetDB で照合する。`AssetType::Prefab` に一致したら `InstantiatePrefabCmd(prefabGuid, parent)` を発行する。 [ウィンドウ間の Asset ドロップ](Editor/AssetBrowser.md#ウィンドウ間の-asset-ドロップ)

| ドロップ先 | 配置 |
| --- | --- |
| Scene Root またはツリーの余白 | Scene のルートに追加する |
| Entity の行 | その Entity の子に追加し、Prefab に保存された Local TRS を使う |

コマンドは描画後に既存の `ECSSystem::Instantiate()` で展開し、生成したルートの Handle を保持する。Undo はこの配置で生成した階層を配下ごと削除し、Redo は同じドロップ先へ再展開する。親を指定した場合は実行時に親を照合する。Edit 中の適用・Undo・Redo が成功したら Scene を未保存にする。 [Prefab の展開](Serialize/ComponentSerialization.md) ・ [再展開後の EntityHandle](#再展開後の-entityhandle)

### Process と Script の追加

選択中の Entity を Inspector で編集できるとき、末尾に `Add Process` と `Add Script` を並べる。各ボタンは検索欄付きのポップアップを開く。検索欄は上に固定し、候補一覧だけをスクロールさせる。検索は名前の部分一致で、英字の大文字・小文字を区別しない。ポップアップの描画は共用し、候補と発行するコマンドをボタンごとに切り替える。

| 操作 | 候補と発行するコマンド |
| --- | --- |
| Add Process | 既存の Process 登録に表示名を持たせる。Inspector は登録済みの表示名と `ProcessHandle` を取得し、選択すると `AddProcessCmd(entity, processHandle)` を発行する |
| Add Script | GameRuntime に登録されたクラス名と GUID を照会する。候補の選択と、Asset Browser から `Add Script` 欄への Script のドロップは、同じ `AddScriptCmd(entity, scriptGuid)` を発行する |

`AddProcessCmd` は既存の `AddProcess` で、不足している要求 Component を追加する。要求が揃っていれば変更なしとする。Undo はこの操作で追加した Component だけを取り除き、Redo は再追加する。既存 Component の値は維持し、保存は Scene の Component 構成に従う。 [Process と構造変更](ECS.md#process-と構造変更)

`AddScriptCmd` は既存の `AttachSceneScript` で Script の実体を追加する。同じ Entity への同じ Script の重複を防ぐ。Undo は GUID で Script を個別に解除し、Redo は再アタッチする。GameRuntime 側には登録候補の照会と、既存の個別解除を GUID で呼ぶ入口を用意する。Edit 中は Script のライフサイクルコールバックを呼ばない。 [Script の設計](GameRuntime/Script.md) ・ [Script の保存](Serialize/ScriptSerialization.md)

両方のコマンドを Editor の共通履歴に積む。Edit 中の適用・Undo・Redo で Scene に変更があった場合は、未保存状態を更新する。 [未保存の変更と保存](#未保存の変更と保存)

### 選択から表示・編集まで

1. Hierarchy で行を選択し、自身が保持する `EntityHandle` を更新する。
2. Inspector は選択 Handle を ECS に渡す。ECS は現在の Slot から Archetype と Chunk 内の行を引く。`ArchetypeSignature::m_types` が、その Entity に付いている `ComponentTypeId` の一覧になる。
3. Inspector は表示対象のフィールドがある Component を表示し、`serializeFields` をインデックス順に走査する。`HideInspector` の項目を省き、`field.ReadForInspector(componentData, entity)` で現在値を取得する。`field.valueType` に対応する ImGui の項目で表示し、`Editable` の項目を編集できるようにする。
4. 入力欄で編集が確定したら、走査中の `ComponentTypeId` と `fieldIndex` を、Entity と新しい値とともに `SetComponentFieldCmd` へ渡す。入力中の値は Inspector が保持し、選択を変えたら作業値を破棄する。コマンドは描画後に適用され、その結果は次の描画で読み直す。 [Archetype の列](../../Engine/Include/ECS/Archetype.h) ・ [SerializeFieldDescriptor](../../Engine/Include/Serialize/SerializeFields.h)

### 名前を変更する例

既存の `Name` は `SERIALIZE_FIELDS` に `("value", &Name::m_value)` を登録している。Entity を選んで `Name` の列に到達したとき、Inspector はその記述子から現在の名前を読む。以下は文字列の入力欄に絞った利用イメージ。`GetTextEditBuffer` は現在値から初期化し、入力中は編集中の文字列を保持する Inspector のバッファを指す。 [Name の宣言](../../Engine/Include/ECS/Component.h#L23)

```cpp
// componentType は Name の型 ID、fieldIndex は serializeFields 内の 0
const auto& field = componentInfo.serializeFields[fieldIndex];
const auto current = field.ReadForInspector(componentData, entity);
auto& buffer = GetTextEditBuffer(entity, componentType, fieldIndex,
    std::get<std::string>(current.m_value));

if (ImGui::InputText("Name", buffer.data(), buffer.size(), ImGuiInputTextFlags_EnterReturnsTrue))
{
    Enqueue(std::make_unique<SetComponentFieldCmd>(entity, componentType, fieldIndex,
        SerializedValue{ std::string(buffer.data()) }));
}
```

Transform は World 位置・回転・スケールを編集する。`SERIALIZE_FIELDS` で各フィールドの `InspectorAccess` に既存の World Getter と Setter を指定する。回転は入力欄では度数の Euler 角で表示し、コマンドには Quaternion の値を渡す。 [Transform の操作](Transform.md#hestiagametransform)

## SettingsWindow

`SettingsWindow` は `Editor` が所有する ImGui の設定パネル。ツールバーの `Settings` から開き、設定の単位をタブで切り替える。初版は `Scene Settings` タブを表示し、ProjectSettings を導入する段階で `Project Settings` タブを加える。

`Scene Settings` では、現在開いている Scene の Sky Material と Sky Texture を既存の Asset 参照欄で選択・解除する。Material を解除すると組み込みの既定 Material に戻る。設定の反映は既存の Scene 編集コマンド経路を使い、変更は Undo／Redo と Scene の未保存判定の対象にする。ファイルへの書き出しは既存の Scene 保存操作で行う。 [SceneSettings](SceneSystem.md#scenesettings) ・ [Scene の保存スキーマ](Serialize/SceneSerialization.md#scene-settings)

## 編集コマンド

World や Asset を変更する各コマンドは `IEditorCommand` を継承する。公開する操作は初回の `Execute`、変更前に戻す `Undo`、記録した変更を再適用する `Redo` とする。各操作は実行時に対象と値を確認し、適用、変更なし、適用拒否、失効のいずれかを返す。Editor のキューと履歴はコマンドを `std::unique_ptr<IEditorCommand>` で所有する。`Enqueue` は実行を予約し、描画後に `Execute` が適用を返したコマンドのうち、`CanUndo()` が `true` のものを Undo スタックに積む。

`IEditorCommand` の `virtual bool CanUndo() const noexcept` は既定で `true` を返す。一回限りの操作は、この関数をオーバーライドして `false` を返す。このコマンドの実行後も既存の Undo／Redo 履歴を維持する。 [Asset の削除](Editor/AssetBrowser.md#asset-とフォルダの削除) ・ [外部ドロップの実行履歴](Editor/AssetBrowser.md#実行履歴)

### Component フィールド設定

Component のフィールド設定は `SetComponentFieldCmd(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex, SerializedValue value)` に統一する。`fieldIndex` は `ComponentInfo::serializeFields` 内の添字で、Component の登録時に宣言順で確定する。`SerializedValue` は文字列、真偽値、数値、配列、Asset 参照などを所有する既存の値型として使う。 [ComponentRegistry](../../Engine/Include/ECS/ComponentRegistry.h) ・ [SerializedValue](../../Engine/Include/Serialize/SerializedEntity.h)

コマンドは実行時に Entity と `componentType` の Component を引き直し、`fieldIndex` の範囲と編集可否を確認する。編集値は `WriteForInspector` で適用し、変更前後の実値は保存用の `read` で取る。Undo／Redo は保存用の `write` で記録した値を復元する。World 値の変換結果もこの経路で Local 値として履歴に残る。履歴には Handle、Component 型 ID、フィールドインデックス、変更前後の値を持つ。履歴が参照するインデックスは登録情報の生存中に有効とする。 [Component の直列化フィールド](Serialize/ComponentSerialization.md#保存フィールドの宣言)

初版の編集対象は `Name.value` と `Tag.value` の文字列、`Layer.value` の 32 ビットのビットマスク、`Transform` の World 位置・回転・スケールとする。タグ名は自由入力とし、空文字列で解除する。編集対象を増やすときは Component のフィールド宣言で公開方法を指定する。 [タグの契約](GameRuntime/World.md#world-の操作)

### Entity の Active 設定

Active は `SetEntityActiveCmd(EntityHandle entity, bool active)` で扱う。実行時に Entity の生存を確認し、`Entity::IsActive` で現在値を読み、`ECSSystem::SetActive` で適用する。変更前後の値を持ち、Component フィールド設定と同じ実行キューと Undo／Redo 履歴に入る。 [Entity のフラグ](../../Engine/Include/ECS/Entity.h) ・ [ECSSystem](../../Engine/Include/ECS/ECSSystem.h)

### ラムダで実装するコマンド

`LambdaEditorCommand(execute, undo, redo)` は操作ごとのラムダ 3 つを所有する `IEditorCommand` の実装で、他のコマンドと同じ `Enqueue` に渡す。各公開操作は対応するラムダを直接呼ぶ。対象が必要な場合は都度 Handle を解決し、Undo／Redo 時は変更対象が履歴の想定どおりか確認する。複数項目をまとめる場合は事前に対象と値を検証し、失敗しても部分変更が残らないようにする。

### 履歴と入力

- `Execute` が適用を返し、`CanUndo()` が `true` のコマンドを Undo 履歴に追加し、Redo 履歴を消去する。Undo／Redo が成功したときは、実行した 1 件を反対側の履歴に移す。
- 数値ドラッグは変更があったフレームごとに適用し、同じ入力操作・対象 Handle・フィールドの連続更新を履歴 1 件にまとめる。最初の成功で変更前の値を保存し、以降は同じコマンドの変更後の値だけを更新する。入力の終了、選択の変更、別の履歴操作でこのまとまりを確定する。
- Undo では現在値がコマンドの変更後、Redo では変更前と一致するときに適用する。値の一致判定は `SerializedValue` の比較を基本とし、回転など独自の等価性が必要なフィールドは登録した判定を使う。回転は Quaternion の符号違いと正規化による丸めを考慮する。再展開後の Handle 解決を含めても対象の Entity や Component を取得できない場合や、Script が同じフィールドを書き換えた場合は、その 1 件を失効として取り除き、理由を表示する。同じ要求で次の履歴は実行しない。ドラッグ中に競合した場合も、その入力操作の追加更新を止める。
- Active の Undo／Redo は通常の `OnEnable`／`OnDisable` 通知を伴う。履歴が復元するのは Active の値で、通知先の Script がすでに行った処理の巻き戻しは含まない。 [Script のコールバック](GameRuntime/Script.md#コールバック)
- Scene の再構築が完了したときに、Engine は同じパスの再ロードも含めて Editor の選択・入力途中の値・実行キュー・履歴をリセットする。解除の基準はパスの変化ではなく World の再構築完了とする。 [Scene の切り替え](SceneSystem.md#切り替え)
- Editor が実行キューと Undo／Redo 履歴を一組所有する。各パネルのボタンと Editor 全体のショートカットは、同じキューに Undo／Redo の要求を積む。操作対象はアクティブパネルの選択にかかわらず、共通履歴の先頭から決まる。

### 再展開後の EntityHandle

`EditorCommandHistory` は、同じ履歴上の Entity が作り直されたときに参照を更新できるよう、`EntityHandle → NextHandle` の対応表を持つ。Prefab の再展開と Hierarchy の作成・複製・貼り付け・削除の復元で共用する。 [Hierarchy のコマンドと履歴](Editor/Hierarchy.md#コマンドと履歴)

1. コマンドは後で復元する階層を削除する前に、ルートと全子孫の Handle を登録する。登録時の `NextHandle` は無効値とする。
2. 階層を再生成したら、再生成前と階層内の同じ位置にある Entity を対応づけ、旧 Handle の `NextHandle` に新 Handle を入れる。Prefab 配置・作成・複製・貼り付けは Redo、削除は Undo で対応を更新する。
3. Entity を参照するコマンドは、Undo／Redo でその操作に必要な Handle を解決する。`ECSSystem::GetLiveEntitySlot(handle)` が `nullptr` なら対応表を引き、再生成を繰り返した場合は生存している Handle に到達するまで `NextHandle` をたどる。解決できたらコマンドが保持する Handle を更新して実行する。解決先がなければ既存の失効扱いとする。

親子変更などで複数の Entity を参照するコマンドは、それぞれの Handle を解決する。ルート指定の空の親 Handle はそのまま使う。生存確認は Slot の世代と状態を照合する `GetLiveEntitySlot()` を使う。Handle の発行規則と Scene の保存形式は既存の契約に従う。 [EntityHandle の定義](../../Engine/Include/API/EntityHandle.h) ・ [生存中の Slot の取得](../../Engine/Source/ECS/ECSSystem.cpp)

対応表は `EditorCommandHistory::Reset()` で履歴と一緒にクリアする。Scene の切り替え・再読み込み、Play／Stop に伴う World の再構築、Editor の終了では既存のリセット経路を使う。保存時や、新規編集で Redo スタックだけを消すときは対応表を保持する。

## 未保存の変更と保存

`Editor` は Scene の未保存フラグと、未保存の Asset GUID の集合を持つ。初版の Asset 保存対象は Material とする。編集コマンドの Execute／Undo／Redo で実際に保存対象が変わったとき、Scene の変更は `MarkSceneDirty()`、Asset の変更は `MarkAssetDirty(guid)` を呼ぶ。同じ GUID の編集は集合の一件にまとまる。Scene のフラグは初回保存前から使え、Component と Script のフィールドは Scene に含めて保存する。

| 操作 | 処理 |
| --- | --- |
| `Save()` | `File > Save` と `Ctrl+S` の共通入口。Edit 中に `SaveScene()` を行い、成功後に `SaveAsset()` を行う。Play 開始前もこの入口を使う |
| `SaveSceneAs()` | `File > Save Scene As…` と `Ctrl+Shift+S` の共通入口。保存ダイアログで選んだパスに `SaveScene(path)` で書き出し、成功後に `SaveAsset()` を行う。別名保存後も現在の Scene は元の GUID を使う |
| `SaveScene()` | SceneSystem の保存経路を使う。通常保存は現在の Scene のパスを使い、未設定ならダイアログを開く。別名保存では指定されたパスを使う |
| `SaveAsset()` | 未保存の GUID を順に `AssetSystem::Save(guid)` に渡す。成功した GUID を集合から外し、失敗した GUID は次の保存に残す |

書き出しは描画後に Editor コマンド、Script、ECS の変更が反映された状態で行う。Scene の書き出しが成功してから Asset を保存する。保存先の選択をキャンセルした場合は、その操作の保存要求を取り消す。通常保存で Scene の書き出しに成功したら、Scene の未保存フラグを解除する。別ファイルへの別名保存では現在の Scene の未保存状態を維持する。保存操作は Undo／Redo 履歴の外で扱う。 [Scene の保存と別名保存](SceneSystem.md#guid-とパスの要求) ・ [Play 開始時の保存](EditorPlayMode.md#compile-と-play-の共通処理) ・ [GUID 指定の Asset 保存](AssetSystem.md#guid-で編集中の-asset-を保存)

Material を改名・移動した場合は同じ GUID で追跡する。Asset やフォルダの削除で AssetDB から登録を外した Material は未保存集合から除き、開いていれば MaterialEditor の対象を解除する。Scene の切り替えや MaterialEditor の開閉をまたいで、未保存の Material を追跡する。 [Asset Browser の削除](Editor/AssetBrowser.md#asset-とフォルダの削除)

別の Scene を開くとき、現在の Scene に未保存の変更があれば「保存／破棄／キャンセル」を確認する。保存を選んだ場合は Scene の保存成功後に切り替える。Editor を閉じるときは Scene と未保存の Material を確認し、保存を選んだ場合は Save の成功後に終了する。保存先ダイアログのキャンセルや書き込み失敗時は、進行中の切り替えまたは終了を取り消す。

## 初版の確認項目

- GameWindow をリサイズ、ドック、切り離ししても、ゲーム映像は 16:9 のまま表示される。サイズ変更後は、`GetScreenSize()`、SceneColor の実寸、投影行列のアスペクト比が一致し、切り離し先からも再作成した SceneColor を参照できる。
- GameWindow と SceneWindow を別の比率で表示し、それぞれのカメラの映像を確認できる。SceneWindow での操作確認は [SceneWindow の初版の確認項目](Editor/SceneWindow.md#初版の確認項目) に定める。
- Development／Shipping はモニター全体を使い、SceneColor から BackBuffer への既存のコピー経路で表示できる。
- 同名の Entity を区別し、非 Active の Entity も選択できる。対象の破棄予約と同じ Scene の再ロードで選択が解除される。
- Asset Browser または Hierarchy から Inspector に移ると、選択元は `SemiSelect` で対象を保持する。次に別の選択元へ移ると、前回の準選択とハイライトを解除する。対象を持たないアクティブ Window も `Select` になり、対象操作は発行しない。
- Entity を選ぶと、その Entity が持つ Component が Archetype の列順で表示される。Entity を切り替えると一覧と値が切り替わる。
- 名前と World 位置・回転・スケールを `SetComponentFieldCmd` で、Active を `SetEntityActiveCmd` で変更し、同じ履歴で順に Undo／Redo できる。Transform の保存と履歴には Local 値が記録される。数値ドラッグの複数フレーム分が履歴 1 件になる。Undo 後に新しい編集を Undo 履歴へ積むと、Redo 履歴が消える。
- 別の Component のフィールドを登録し、同じコマンドで変更と Undo／Redo ができる。登録されていないフィールドや値型の不一致は適用拒否となる。履歴の対象 Component を外した場合はその履歴が失効する。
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

DX12Backend は新規描画を止め、Direct Queue の処理完了を待ってから `Editor::Finalize` を呼ぶ。Editor は切り離しウィンドウの破棄を含む DX12 バックエンドの終了処理を呼び、Win32 バックエンド、ImPlot／ImGui コンテキスト、GameWindow と SceneWindow の SRV を含む UI 用 SRV ヒープをこの順に解放する。その後で DX12Backend が借用を終了して各ビューの描画先や Device を解放し、App がメイン HWND を破棄する。

Performance パネルを使った CPU 計測の追加設計は [Profiler](Profiler.md) に定める。
