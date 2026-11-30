# Editor の UI と World 編集

## 対象と依存

`Editor|x64` で Dear ImGui `v1.93.1-docking` と ImPlot `v1.1` を使う。公式 Win32／Direct3D 12 バックエンドも同じ ImGui タグから取り込む。ヘッダーは `ThirdParty/Include/`、実装は `ThirdParty/Source/` に置き、Engine.dll でソースからビルドする。Development、Shipping、Test のビルド対象からは外す。Game.dll は既存の SDK 境界を使う。 [外部依存の配置](../../ThirdParty/README.md)

メインウィンドウにドックスペースを置き、Performance、Hierarchy、Inspector を表示する。パネルはメインウィンドウ内のドックやフロートに加えて、外部のネイティブウィンドウに切り離し、再ドックできる。Hierarchy と Inspector は実行中の単一 `ECSWorld` を対象とし、ゲーム更新は継続する。既存の Win32 メニューは Scene の読み込みと保存を担当する。レイアウトの永続化は [OpenDecisions](../OpenDecisions.md) で扱う。 [公式 Docking ガイド](https://github.com/ocornut/imgui/wiki/Docking)

## 初期化と所有

1. App がメインの HWND を作り、既存の Engine API から Engine を初期化する。
2. Engine が `Editor` を所有する。`Editor` は各パネル、選択中の `EntityHandle`、操作の実行キューと Undo／Redo 履歴を所有する。
3. Engine は Editor を GraphicsSystem に渡す。DX12Backend は Device、Direct Queue、描画ターゲット、フレーム資源を揃えた後で Editor の初期化を呼び、描画と終了処理の間だけ借用する。Editor は ImGui／ImPlot のコンテキストと UI 用の shader-visible SRV ヒープを所有する。Win32 バックエンドにはメイン HWND、DX12 バックエンドには Device、Direct Queue、色ターゲット形式、同時フレーム数と SRV の確保・返却を渡す。
4. ImGui の `DockingEnable` と `ViewportsEnable` を有効にする。初期化に失敗した場合は確保済みの UI 資源を解放し、DX12Backend の初期化を失敗させる。

## Win32 メッセージ

メインウィンドウのメッセージは `Application::WindowProc` → `Engine::ProcessMessage` → `Editor::ProcessMessage` の順に渡す。Editor は Win32 バックエンドの処理結果を返す。バックエンドが処理済みであれば Engine はその結果を App に返し、それ以外は既存の入力処理を続ける。切り離し先の HWND とそのメッセージは公式バックエンドが管理し、App の既存メッセージループで配送する。

マウスとキーは ImGui に渡し、`WantCaptureMouse`／`WantCaptureKeyboard` で対応するゲーム入力を抑止する。入力先が Editor に移ったときは `InputSystem` の対象デバイスに残っている押下状態と差分を解消する。フォーカス通知はキャプチャ中も `InputSystem` に届くようにする。 [InputSystem の設計](InputSystem.md) ・ [Dear ImGui の入力連携](https://github.com/ocornut/imgui/blob/v1.93.1-docking/docs/FAQ.md)

## 描画サイクル

1. `GraphicsSystem::Render` は従来どおりフレームを開始し、`DX12Backend::Draw` で Scene を記録する。
2. `DX12Frames::EndDraw` で Scene の記録後、BackBuffer へのコピー前に `Editor::Render` を呼ぶ。Editor は DX12／Win32 の `NewFrame` と `ImGui::NewFrame` を呼び、ドックスペースと各パネルを構築する。Hierarchy を Inspector より先に構築し、選択を同じフレームの Inspector に表示する。Performance は Profiler が公開したフレーム履歴を参照する。`ImGui::Render` 後に UI 用ヒープをバインドし、Scene の色ターゲットへ UI を重ねる。
3. 既存の BackBuffer コピーを記録し、主コマンドリストを同じ Direct Queue に送信する。その直後に `UpdatePlatformWindows` と `RenderPlatformWindowsDefault` を呼んで切り離したウィンドウを更新・描画する。続く既存のフレームフェンスは両方の描画送信より後に Signal し、メインウィンドウを Present する。 [公式 Win32／DX12 サンプル](https://github.com/ocornut/imgui/blob/v1.93.1-docking/examples/example_win32_directx12/main.cpp)
4. `GraphicsSystem::Render` が戻った後、Engine は Editor の操作キューを順に処理する。続いて既存の `GameRuntime::EndFrame`、`ECSSystem::EndFrame`、Scene 保存、Scene 切り替えを実行する。Active 変更に伴う Script 通知は World の構成を変え得るため、すべてのパネルが World の参照を使い終わった後にコマンドを実行する。同じフレームに保存要求がある場合は、編集と `EndFrame` を経た World が保存対象となる。 [SceneSystem のフレーム末尾処理](SceneSystem.md#フレーム末尾での処理) ・ [Script と Entity の寿命](GameRuntime/Script.md#entity-との寿命の同期)

## Hierarchy と Inspector

`EditorWindow` はパネルの総称とする。`HierarchyWindow` と `InspectorWindow` は `Editor` が所有する具体型とし、各ウィンドウが ImGui の表示と操作入力を担当する。選択は Editor 内で一つだけ持ち、ウィンドウ間の受け渡しには `EntityHandle` を使う。Entity や Component への参照はそのフレームの読み取り中だけ借用する。描画前に選択の生存と世代を確認し、破棄予約済みの対象は選択から外す。 [ECS の設計](ECS.md)

- **Hierarchy** は現在の Scene 名と親子ツリーを表示する。`TransformHierarchy` の Archetype クエリでルートを収集し、ルートは Handle のインデックス順、展開した子は `m_children` の順に表示する。非 Active は薄く表示し、破棄予約済みは表示対象から除く。行クリックで単一選択、余白クリックで解除し、展開矢印は開閉を担当する。行の ImGui ID は表示名から独立させ、Handle のインデックスと世代を使う。 [Transform の親子関係](Transform.md#transformhierarchy) ・ [Dear ImGui の ID Stack](https://github.com/ocornut/imgui/blob/v1.93.1-docking/docs/FAQ.md)
- **Inspector** は選択中の Entity の Active と、その Entity が持つ Component を表示する。Component は `ArchetypeSignature::m_types` の順、フィールドは `ComponentInfo::serializeFields` の配列順とする。将来、表示順を設定できるようにする段階で、Editor 側が `ComponentTypeId` と登録時のフィールドインデックスを持って並べ替える。

### 選択から表示・編集まで

1. Hierarchy で行を選択し、`Editor` の選択中の `EntityHandle` を更新する。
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

## 編集コマンド

World を変更する各コマンドは `IEditorCommand` を継承する。公開する操作は初回の `Execute`、変更前に戻す `Undo`、記録した変更を再適用する `Redo` とする。各操作は実行時に対象と値を確認し、適用、変更なし、適用拒否、失効のいずれかを返す。Editor のキューと履歴はコマンドを `std::unique_ptr<IEditorCommand>` で所有する。`Enqueue` は実行を予約し、描画後に `Execute` が適用を返した時点で Undo スタックに積む。

### Component フィールド設定

Component のフィールド設定は `SetComponentFieldCmd(EntityHandle entity, ComponentTypeId componentType, std::size_t fieldIndex, SerializedValue value)` に統一する。`fieldIndex` は `ComponentInfo::serializeFields` 内の添字で、Component の登録時に宣言順で確定する。`SerializedValue` は文字列、真偽値、数値、配列、Asset 参照などを所有する既存の値型として使う。 [ComponentRegistry](../../Engine/Include/ECS/ComponentRegistry.h) ・ [SerializedValue](../../Engine/Include/Serialize/SerializedEntity.h)

コマンドは実行時に Entity と `componentType` の Component を引き直し、`fieldIndex` の範囲と編集可否を確認する。編集値は `WriteForInspector` で適用し、変更前後の実値は保存用の `read` で取る。Undo／Redo は保存用の `write` で記録した値を復元する。World 値の変換結果もこの経路で Local 値として履歴に残る。履歴には Handle、Component 型 ID、フィールドインデックス、変更前後の値を持つ。履歴が参照するインデックスは登録情報の生存中に有効とする。 [Component の直列化フィールド](Serialize/ComponentSerialization.md#保存フィールドの宣言)

初版の編集対象は `Name.value` と `Tag.value` の文字列、`Layer.value` の 32 ビットのビットマスク、`Transform` の World 位置・回転・スケールとする。タグ名は自由入力とし、空文字列で解除する。編集対象を増やすときは Component のフィールド宣言で公開方法を指定する。 [タグの契約](GameRuntime/World.md#world-の操作)

### Entity の Active 設定

Active は `SetEntityActiveCmd(EntityHandle entity, bool active)` で扱う。実行時に Entity の生存を確認し、`Entity::IsActive` で現在値を読み、`ECSSystem::SetActive` で適用する。変更前後の値を持ち、Component フィールド設定と同じ実行キューと Undo／Redo 履歴に入る。 [Entity のフラグ](../../Engine/Include/ECS/Entity.h) ・ [ECSSystem](../../Engine/Include/ECS/ECSSystem.h)

### ラムダで実装するコマンド

`LambdaEditorCommand(execute, undo, redo)` は操作ごとのラムダ 3 つを所有する `IEditorCommand` の実装で、他のコマンドと同じ `Enqueue` に渡す。各公開操作は対応するラムダを直接呼ぶ。対象が必要な場合は都度 Handle を解決し、Undo／Redo 時は変更対象が履歴の想定どおりか確認する。複数項目をまとめる場合は事前に対象と値を検証し、失敗しても部分変更が残らないようにする。

### 履歴と入力

- 実際に値が変わったコマンドを Undo 履歴に追加し、Redo 履歴を消去する。変更なしや適用拒否では履歴を進めない。Undo／Redo が成功したときに、実行した 1 件を反対側の履歴に移す。
- 数値ドラッグは変更があったフレームごとに適用し、同じ入力操作・対象 Handle・フィールドの連続更新を履歴 1 件にまとめる。最初の成功で変更前の値を保存し、以降は同じコマンドの変更後の値だけを更新する。入力の終了、選択の変更、別の履歴操作でこのまとまりを確定する。
- Undo では現在値がコマンドの変更後、Redo では変更前と一致するときに適用する。値の一致判定は `SerializedValue` の比較を基本とし、回転など独自の等価性が必要なフィールドは登録した判定を使う。回転は Quaternion の符号違いと正規化による丸めを考慮する。対象の Entity や Component が失われた場合や、Script が同じフィールドを書き換えた場合は、その 1 件を失効として取り除き、理由を表示する。同じ要求で次の履歴は実行しない。ドラッグ中に競合した場合も、その入力操作の追加更新を止める。
- Active の Undo／Redo は通常の `OnEnable`／`OnDisable` 通知を伴う。履歴が復元するのは Active の値で、通知先の Script がすでに行った処理の巻き戻しは含まない。 [Script のコールバック](GameRuntime/Script.md#コールバック)
- Scene の再構築が完了したときに、Engine は同じパスの再ロードも含めて Editor の選択・入力途中の値・実行キュー・履歴をリセットする。解除の基準はパスの変化ではなく World の再構築完了とする。 [Scene の切り替え](SceneSystem.md#切り替え)
- Editor の `Undo`／`Redo` 操作は同じ実行キューに要求を積む。ショートカットは Editor パネルのフォーカス中に受け付け、文字入力中は入力欄自身の Undo／Redo を優先する。

## 初版の確認項目

- 同名の Entity を区別し、非 Active の Entity も選択できる。対象の破棄予約と同じ Scene の再ロードで選択が解除される。
- Entity を選ぶと、その Entity が持つ Component が Archetype の列順で表示される。Entity を切り替えると一覧と値が切り替わる。
- 名前と World 位置・回転・スケールを `SetComponentFieldCmd` で、Active を `SetEntityActiveCmd` で変更し、同じ履歴で順に Undo／Redo できる。Transform の保存と履歴には Local 値が記録される。数値ドラッグの複数フレーム分が履歴 1 件になる。Undo 後の新しい編集で Redo 履歴が消える。
- 別の Component のフィールドを登録し、同じコマンドで変更と Undo／Redo ができる。登録されていないフィールドや値型の不一致は適用拒否となる。履歴の対象 Component を外した場合はその履歴が失効する。
- Script が書き換えた値や、再利用された Entity Slot の値を古いコマンドが上書きしない。失効は 1 回につき履歴 1 件を処理する。
- ラムダを使ったコマンドを同じキューから実行し、Undo／Redo できる。編集・Undo・Redo と同一フレームの保存に、それぞれの結果が含まれる。
- ドック中と切り離し中にパネルを操作できる。Editor へのマウス・キー入力がゲーム操作に伝わらず、入力先を切り替えた後も押下状態が残らない。

## 終了

DX12Backend は新規描画を止め、Direct Queue の処理完了を待ってから `Editor::Finalize` を呼ぶ。Editor は切り離しウィンドウの破棄を含む DX12 バックエンドの終了処理を呼び、Win32 バックエンド、ImPlot／ImGui コンテキスト、UI 用 SRV ヒープをこの順に解放する。その後で DX12Backend が借用を終了して既存のフレーム資源や Device を解放し、App がメイン HWND を破棄する。

Performance パネルを使った CPU 計測の追加設計は [Profiler](Profiler.md) に定める。
