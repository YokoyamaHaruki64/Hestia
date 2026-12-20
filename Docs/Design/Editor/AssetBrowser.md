# Asset Browser の機能とレイアウト

Asset Browser は Editor のドッキングウィンドウとして、ゲームの Asset と組み込み Asset を一覧表示する。既定の配置は GameWindow の下とする。 [Editor の UI](../Editor.md)

![Asset Browser のレイアウト](AssetBrowserLayout.svg)

## レイアウトと表示データ

| 領域 | 表示 |
| --- | --- |
| 上部 | 現在のフォルダまでのパンくず、検索欄、Asset 型フィルター |
| 左側 | `Assets` と `Builtin` をルートとするフォルダツリー |
| 右側 | 固定幅のタイルをグリッドに並べ、ウィンドウ幅に応じて列数を変える。通常表示では現在のフォルダ直下のフォルダを先に、その後に Asset を並べる |

Asset は種類ごとの共通サムネイルを使う。Mesh・Material・Prefab などは色と形で区別し、フォルダにはフォルダ用のサムネイルを使う。Asset タイルには拡張子付きの名前を1行で表示し、長い名前は省略してホバーで全文を表示する。選択したタイルは枠と背景で示す。

AssetDB の登録情報を読み取り専用で列挙し、`AssetInfo::builtin` で所属ルートを、`path` でフォルダとファイル名を決める。フォルダは各ルートの実ディレクトリを `WinFileSystem::ListDirectories` で取得し、空フォルダもツリーに表示する。`Builtin` の Asset は閲覧・選択に使える。 [AssetDB の設計](../Asset/AssetDB.md) ・ [WinFileSystem](../WinFileSystem.md)

## 現在地と画面の遷移

`AssetBrowser` は Browser 内のルート名を含む相対パスを `currentDirectory` に持つ。初期値は `Assets`。値の例は `Assets/Models/Character` と `Builtin/Shaders`。パンくずにはその構成要素を並べ、上位フォルダは `ImGui::TextLink()` による下線付きリンク、末尾の現在地は通常のテキストで表示する。

| 操作 | 結果 |
| --- | --- |
| ツリーのフォルダ名をクリック | フォルダへ移動する |
| ツリーの開閉矢印をクリック | 枝を開閉する。現在地はそのまま |
| フォルダタイルをダブルクリック | フォルダへ移動する |
| パンくずのリンクをクリック | 指した上位フォルダへ移動する |
| Asset タイルをシングルクリック | タイルを選択する |
| Material タイルをダブルクリック | `Editor::OpenMaterial(guid)` で対象を開く |
| 検索語を入力 | 現在地とその配下の Asset を対象に絞り込む。ホバーで相対パスも確認できる |
| 型フィルターを変更 | Asset を型で絞る。通常のフォルダ表示ではフォルダタイルも表示する |

フォルダ移動の入口は `NavigateTo(directory)` に揃える。現在地が変わったら `currentDirectory` を更新し、検索語とタイルの選択を解除してグリッドの先頭へ戻す。型フィルターは引き継ぐ。その後 `UpdateDirectory()` でパンくずと一覧を更新し、ツリーでは現在地を選択表示して親階層を開く。

検索と型フィルターの変更も `UpdateDirectory()` で一覧に反映する。フォルダ一覧は初期化、AssetDB の再走査、モデルインポートやフォルダ操作で構成が変わったときに取り直す。フォルダ移動や検索には取得済みの一覧を使う。

## タイルの右クリック

右クリックしたタイルを選択して ImGui のコンテキストメニューを開く。メニューは **共通の参照操作 → 共通のファイル操作 → 種別操作** の順で並べ、表示項目があるグループ同士の間にだけ区切り線を置く。

| グループ | 項目 | 操作と対象 |
| --- | --- | --- |
| 共通の参照操作 | Show in Explorer | Asset は Explorer でファイルを選択し、フォルダはその場所を開く |
| 共通の参照操作 | Copy Asset Path | AssetDB のルート相対パスをコピーする。`Models/Character/Body.mesh` のように `Assets::Load<T>()` へ渡せる形式とする |
| 共通のファイル操作 | Rename | タイルの名前欄を入力欄に切り替える。Edit 中の `Assets` 側のファイルとフォルダで使う |
| 共通のファイル操作 | Delete | Edit 中の `Assets` 側のファイルとフォルダを、Windows の確認後にゴミ箱へ移す |
| 種別操作 | Open | フォルダに対して `NavigateTo(directory)` を呼ぶ |
| 種別操作 | Open Scene | Edit 中に Scene を開く。未保存の確認は File メニューから開く場合と同じ処理を使う。 [Editor の保存](../Editor.md#未保存の変更と保存) |
| 種別操作 | Edit Material | ダブルクリックと同じ入口で Material Editor を開く。 [Material Editor の開き方](MaterialEditor.md#開き方とフォーカス) |

Explorer を開く操作は WinFileSystem へ渡す。メニューの描画と入力は、Hierarchy と同じ ImGui の `BeginPopupContextItem()` を使う。 [Hierarchy の右クリック処理](../../../Engine/Source/Editor/Panel/HierarchyWindow.cpp)

## 対象の選択とショートカット

`AssetBrowser`は選択したAssetを`AssetGuid`、フォルダを相対パスで保持する。`Select`では選択を強調し、`SemiSelect`では弱く強調する。`None`に遷移したら対象の選択と入力中の名前を解除する。Asset Browserへフォーカスが移ると、Editorは遷移表に従ってHierarchyの選択を解除する。 [EditorWindowとフォーカス遷移](../Editor.md#editorwindow-とフォーカス遷移)

`Editor::CheckShortcutKey()` は Asset Browser が `Select` のとき、`F2` を Rename、`Delete` を Delete の操作へ配送する。各操作はコンテキストメニューと同じ入口で選択対象を照合する。名前の入力中は入力欄がキーを使う。編集可能な対象は Edit 中の `Assets` 配下の項目とする。ルートと `Builtin` は閲覧に使う。 [Editor のショートカット](../Editor.md#ショートカット)

## フォルダ作成・改名・移動

グリッドの余白メニューから Create Folder を実行すると、現在地に `NewFolder` を作成する。同名の項目があれば空いている連番を使う。作成に成功したら一覧を更新し、新しいタイルを選択してその場で名前の入力を始める。

Rename はタイルのファイル名をインライン入力に切り替える。Asset では拡張子を維持する。Enter で変更を予約し、Escape で入力を取り消す。フォルダ作成直後に Escape を押した場合は、作成済みのフォルダがその名前で残る。フォルダ作成と改名はそれぞれ一件の Undo とする。

Asset タイルを、左のツリーのフォルダ行か右のフォルダタイルへドラッグ＆ドロップする。Edit 中に `Assets` の書き込み可能なフォルダへドロップしたとき、Asset の GUID と移動先を既存の Editor コマンド経路に渡す。改名・移動では本体と .meta を一組で扱い、同じ GUID で参照を引き継ぐ。成功後は更新された AssetDB を表示に反映する。 [分割インポート後の Asset 管理](../Asset/ModelImportProposal.md#asset-browser-と移動)

| コマンド | 保持する値 | Execute／Undo／Redo |
| --- | --- | --- |
| `CreateFolderCmd` | 作成先の相対パス | 現在のフォルダ直下に作成し、Undo では空の場合だけ削除する。Redo で同じ場所に作り直す |
| `MoveAssetItemCmd` | GUID、移動元、移動先の相対パス | 改名と移動を同じコマンドで扱う。本体と .meta の移動が揃った後で AssetDB のパスを更新する。Undo は逆向き、Redo は元の向きで適用する |
| `RenameFolderCmd` | 改名前後の相対パス | フォルダを改名し、配下の Asset のパス索引を同じ GUID で更新する。Undo は逆向き、Redo は元の向きで適用する |

コマンドは単体のファイル操作を WinFileSystem に委ね、本体と .meta の片方だけが移動した場合の切り戻しを担当する。フォルダ作成・改名の Execute／Undo／Redo が成功したらフォルダ一覧を取り直す。 [WinFileSystem のパス操作](../WinFileSystem.md#パス操作)

- **Scene**。開いている Scene と Play 開始前の復元先は GUID で保持する。改名・移動後の表示、上書き保存、Stop は同じ GUID の最新のパスを使う。起動時などにパスで指定する参照は、ファイルを移した場合に指定側のパスを更新する。 [SceneSystem の GUID とパス](../SceneSystem.md#guid-とパスの要求)
- **Script の .cpp**。本体と .meta を組にして移動し、Scene に保存された Script の GUID を維持する。初版では、移動・改名後の .cpp をゲームプロジェクトに手動で登録し直してからビルドする。GUID によるプロジェクト登録の追跡は将来の拡張とする。

## Asset とフォルダの削除

1. Asset Browser はメニューかショートカットで指定した対象を Editor に渡す。Editor は ImGui の描画後、親 HWND を指定した Windows の `MessageBoxW` で確認する。対象名を表示し、フォルダの場合は配下も対象であることを伝える。既定のボタンは「いいえ」とする。
2. 「はい」を選んだ場合に限り、対象を指定した `DeleteAssetItemCmd` を実行キューに積む。コマンドは実行時に対象を照合し、Asset は本体と .meta を一組で、フォルダは配下一式を Windows のゴミ箱へ移す。
3. 削除した Asset の登録を AssetDB から外し、フォルダ一覧とグリッドを更新する。一部で失敗した場合も、削除された本体を確認してその登録を解除し、失敗した操作をログに記録する。

`DeleteAssetItemCmd::CanUndo()` は `false` を返す。削除後も既存の Undo／Redo 履歴を維持する。開いている Scene を含む削除の可否は別途決める。 [Editor の編集コマンド](../Editor.md#編集コマンド) ・ [WinFileSystem のパス操作](../WinFileSystem.md#パス操作)

登録を解除した Material の GUID は Editor の未保存集合から除く。Material Editor で開いていた対象なら表示も解除する。 [未保存の変更と保存](../Editor.md#未保存の変更と保存)

## ウィンドウ間の Asset ドロップ

Asset Browser から別の Editor ウィンドウへドラッグするときは、対象の `AssetGuid` を渡す。ドロップ先は `AssetDB::FindByGuid` で対象を引き、`AssetInfo::type` を取得する。

### Inspector の型照合

既存の `AssetType` を Engine と Game が共有する `API/AssetTypes.h` に置く。Asset の実体型から `AssetType` への対応は共用する。Game 側では Facade から対応する実体型を求め、同じ対応を使う。

- Component は、`SERIALIZE_FIELDS` の登録時にメンバー型から期待型を求めて `SerializeFieldDescriptor` に入れる。MeshRenderer の `mesh` は `Mesh`、`materials` は配列の要素型から `Material` と分かる。GUID の読み書きは既存の登録済み Getter／Setter を使う。
- Script は、生成コードがメンバーの `decltype` から Facade の期待型を求めて `ScriptFieldValue` に入れる。`SERIALIZE() Material mat;` は `Material` として通知する。 [Asset Facade の設計](../Asset/AssetFacade.md)

Inspector はドロップされた Asset の型と代入先の期待型を比べ、型が一致した場合にだけ既存のフィールド変更コマンドへ GUID を渡す。期待型は欄の宣言から得るため、現在の値が未設定でも照合できる。

### Inspector の参照欄

他の Inspector の入力欄と同じ高さの横長の欄に、参照先の Asset 相対パスを表示する。幅に収まらない場合はパスの左側を省略して、`…/Character.prefab` のようにファイル名と拡張子を見せる。ホバーするとフルパスを表示し、参照が空なら `None` とする。

参照欄全体をドロップ先にする。右端の `×` は、フィールド変更コマンドで参照を空の GUID にする。解除した参照は Undo で戻せる。Material 配列はスロットごとに欄を表示し、ドロップや解除の対象になったスロットだけを変更する。

### Script のアタッチ

Script の .cpp タイルを Inspector の `Add Script` 欄にドロップする。GUID は対象 Entity に付ける Script 型を指定する。候補一覧から選ぶ操作と同じ `AddScriptCmd` を発行し、GameRuntime に登録された型を既存の `AttachSceneScript` で解決する。Entity に付いた実体は Game 側の `ScriptRef<T>` から扱う。 [Inspector の追加操作](../Editor.md#process-と-script-の追加) ・ [GameRuntime API](../../../GameCore/Include/API/GameRuntimeAPI.h)

### Hierarchy への Prefab ドロップ

Prefab タイルを Hierarchy にドラッグすると、その Asset の GUID を渡す。ドロップ先に応じた親の指定と `InstantiatePrefabCmd` の発行は Hierarchy が行う。 [Hierarchy への Prefab ドロップ](../Editor.md#hierarchy-への-prefab-ドロップ)

## Explorer からのドロップ

初版の受信先はメイン HWND にある Asset Browser とする。Windows の `WM_DROPFILES` を受けたら、`DragQueryFileW` でコピー元のパス配列、`DragQueryPoint` でドロップ座標を取り出して Editor に渡し、`DragFinish` でハンドルを解放する。処理済みのメッセージは `WindowMessageResult` で明示し、App から `0` を返す。 [Windows のドロップメッセージ](https://learn.microsoft.com/en-us/windows/win32/shell/wm-dropfiles) ・ [Engine のメッセージ配送](../../../Engine/Source/Engine.cpp)

Edit 中の `Assets` で、フォルダ行またはフォルダタイルに落とした場合はそのフォルダをコピー先にする。グリッドの余白に落とした場合は `currentDirectory` を使う。Asset Browser はコピー先を確定し、**一回のドロップを一件の `DropItemCmd`** として既存の実行キューに積む。複数選択したファイルやフォルダも、その一件で扱う。

### Execute

1. コマンドはコピー元のパス配列とコピー先フォルダを持つ。コピー先の衝突を確認し、`WinFileSystem::CopyItem` で一式を配置する。フォルダの階層と内容はそのままコピーし、ファイル本体に隣接する既存の .meta も同じ一式として扱う。
2. コピーが揃ってから、対応する Asset を確認する。有効な既存 .meta は引き継ぎ、不足分に新しい GUID を発行する。AssetDB に登録済みの GUID や、同じドロップ内で重複した GUID は失敗とする。
3. モデル素材は `ModelImporter` へ渡す。OBJ の .mtl や glTF の外部バッファも、先にまとめてコピーすることで同じ相対位置から参照できる。同名の出力フォルダに対応する Prefab と .meta が揃っている場合は、コピー済みの展開結果を登録する。それ以外の出力フォルダの衝突はインポート失敗とする。

コピー・メタデータ作成・インポート・登録のいずれかが失敗した場合は、この操作で追加したファイルと登録を切り戻す。元の素材や既存のコピー先は作業前の状態を保つ。 [モデルの分割インポート](../Asset/ModelImportProposal.md)

### 実行履歴

`DropItemCmd` は既存の実行キューで `Execute()` を実行し、`bool CanUndo() const noexcept override` は `false` を返す。取り込みが成功したらフォルダ一覧と Asset の表示を更新し、Undo／Redo 履歴は維持する。`Undo()` と `Redo()` の戻り値は `Rejected` とする。 [Editor の編集コマンド](../Editor.md#編集コマンド)

失敗した取り込みの切り戻しは `Execute()` の中で扱う。取り込み済み Asset は [確認付きの削除](#asset-とフォルダの削除) から取り除ける。
