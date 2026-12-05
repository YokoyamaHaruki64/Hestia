# Material Editor の設計

`MaterialEditor` は既存の `.material` を編集する専用の `EditorWindow`。Editor が一つ所有する。Material は AssetSystem が保持する共有 Asset で、変更はその Material を参照するすべての描画に反映する。Edit 中は `Assets` 配下の Material を編集でき、`Builtin` の Material は閲覧できる。新規作成と専用プレビューは後続とし、初版は既存の Material を GameWindow で見ながら調整する。 [Material の保存・読み込み](../Asset/MaterialSerialization.md) ・ [Editor のフォーカス遷移](../Editor.md#editorwindow-とフォーカス遷移)

## 開き方とフォーカス

1. Asset Browser で Material タイルをダブルクリックするか `Edit Material` を選ぶ。Inspector では設定済みの Material 参照欄から開く。どちらも `Editor::OpenMaterial(AssetGuid)` を呼ぶ。
2. Editor は受け取った GUID を `MaterialEditor` に渡し、表示とフォーカスを予約する。MaterialEditor は描画時に予約を取り出し、GUID から Material を解決して対象を更新する。
3. フォーカス要求は `MaterialEditor` の `Begin()` の直前に `ImGui::SetNextWindowFocus()` で一度だけ適用する。ドック内で別のタブに隠れている場合は、同じドックの Material Editor タブが前面に出る。表示の切り替えは次フレームでよい。

ImGui の Window 名は `Material Editor` で固定する。編集中の Material の GUID は Window のフォーカス状態や Hierarchy の選択から独立して保持する。Material の改名・移動後も同じ GUID から現在のパスを表示する。

## レイアウトと入力

![Material Editor のレイアウト](MaterialEditorLayout.svg)

| 項目 | 表示と操作 |
| --- | --- |
| 対象 Material | 上部に Asset の相対パスを表示する。Asset Browser から Material をドロップすると対象が切り替わる |
| Material 名 | ファイル名から拡張子を除いた名前を表示する。改名は Asset Browser で行う |
| Shader | 参照先のパスを表示する。MaterialShader をドロップすると Shader を差し替える |
| Properties | Shader の宣言順に、型に応じた入力欄を表示する。色はカラーピッカー、`Range` はスライダー、Texture はパス付きのドロップ欄で扱う |

参照欄が狭いときはパスの左側を省略し、ホバー時に全体を表示する。ドロップされた GUID は AssetDB で照合し、欄が求める `AssetType` と一致するものを受け付ける。Shader と Texture は `Builtin` の Asset も参照できる。 [Asset Browser のドロップ](AssetBrowser.md#ウィンドウ間の-asset-ドロップ)

Property は `MaterialShader::GetProperties()` から定義を、Material から現在の `MaterialPropertyValue` を読む。表示名と `Range` の上下限は、Shader の解析時に取得した値を記述子へ残して使う。コマンドと保存では宣言上の識別子を使い、表示名はラベルに使う。 [Material の値と Shader のレイアウト](../MaterialShader.md#material-の値と-shader-のレイアウト)

## 編集コマンド

両コマンドは `IEditorCommand` を継承し、Editor の共通キューと Undo／Redo 履歴を使う。対象の Material を実行時に GUID から解決し、既存の Material の更新経路で値と描画用キャッシュを更新する。変更の適用に成功したときに `Editor::MarkAssetDirty(guid)` を呼ぶ。 [Editor の編集コマンド](../Editor.md#編集コマンド) ・ [未保存の変更と保存](../Editor.md#未保存の変更と保存)

| コマンド | 保持する値と操作 |
| --- | --- |
| `SetMaterialPropertyCmd` | Material の GUID、Property ID、変更前後の `MaterialPropertyValue` を保持する。実行時に Property と値型を照合し、数値・色・Texture 参照などを同じ経路で更新する |
| `SetMaterialShaderCmd` | Material の GUID、変更前後の Shader の GUID、変更前の Property 値一式を保持する。差し替えは既存の `Material::SetShader()` を使う。Undo では旧 Shader と旧 Property 値を復元し、Redo では差し替えを再適用する |

スライダーなどの数値ドラッグは変更があったフレームごとに描画へ反映し、同じドラッグ・Material GUID・Property ID の連続操作を履歴 1 件にまとめる。最初の値から最後の値までを Undo／Redo の対象にする。

## 保存と対象の寿命

書き出しは Editor 全体の `File > Save` から行う。MaterialEditor を閉じたり対象を切り替えたりしても、未保存の Material は Editor が追跡する。Asset Browser で開いている Material の削除が成功したときは、対象表示を解除する。フォルダ削除の場合も同じ扱いとする。 [Editor の保存](../Editor.md#未保存の変更と保存) ・ [Asset とフォルダの削除](AssetBrowser.md#asset-とフォルダの削除)

## 確認項目

- Inspector と同じドックにある MaterialEditor が背面にある状態で、Asset Browser と Inspector の両方から対象を切り替えて前面に出せる。ドック位置を維持する。
- Material・Shader・Texture の各欄は適合する Asset だけを受け取る。Builtin の Material を開くと値を閲覧できる。
- 数値の連続ドラッグが履歴 1 件になり、同じ Material を共有する描画へ適用される。Shader を変更するとき、旧 Shader にしかない Property の編集値も Undo で復元できる。
- 複数の Material を切り替えて編集し、`Save` でまとめて保存できる。改名後は新しいパスに保存し、削除が成功した Material は保存対象と表示対象から外れる。
