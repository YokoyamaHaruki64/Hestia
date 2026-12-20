# Hierarchy の Entity 操作

Hierarchy は現在の World の Entity を選択し、Edit 中に右クリックメニューから編集する。構造変更と改名は共通の Editor コマンドキューへ積み、描画後に反映する。適用・Undo・Redo に成功した変更は Scene を未保存にする。 [Editor の編集コマンド](../Editor.md#編集コマンド) ・ [未保存の変更と保存](../Editor.md#未保存の変更と保存)

親子関係の読み取り（ツリーの表示、子孫の列挙）は`EntityHierarchy`だけを使う。親の変更は空間ごとのProcessを通し、3DのEntityは`TransformProcess::SetParent`、UIのEntityは`UITransformProcess::SetParent`を使う。`EntityHierarchy`の構造だけの付け替えは、座標の保持とStaticの不変条件を飛ばすためEditorから直接呼ばない。 [Transformの親子関係](../Transform.md#transformhierarchy)

## 右クリックメニュー

Scene Root とツリーの余白は `Create Empty` と `Paste` の共通メニューを開く。Entity の行は右クリックした行を対象にし、Inspector にもその Entity を渡す。Entity メニューは作成、改名・複製・コピー・貼り付け・親の変更、削除の順に並べ、操作のまとまりの間に区切り線を入れる。

| 項目 | 表示先 | 操作 |
| --- | --- | --- |
| `Create Empty` | Scene Root、余白 | Scene のルートに既定構成の Entity を作る |
| `Create Empty Child` | Entity | 対象の子に既定構成の Entity を作る |
| `Rename` | Entity | 行の名前を入力欄に切り替える。Enter で確定し、既存の `SetComponentFieldCmd` を使う。Esc で取り消す |
| `Duplicate` | Entity | 対象と全子孫を複製し、複製したルートを元の Entity と同じ親の下に追加する。元がルートなら Scene のルートに追加する |
| `Copy` | Entity | 対象と全子孫の保存データを Editor の Clipboard に入れる |
| `Paste` | Scene Root、余白、Entity | Scene Root と余白ではルートに追加する。Entity 行では対象の子に追加する。Clipboard が空ならグレーアウトする |
| `Move to Root` | 親を持つEntity | `ReparentEntityCmd`でルートへ移す。3DのEntityは`TransformProcess::SetParent`の`KeepWorld`で操作時点のWorld TRSを維持する |
| `Delete` | Entity | 対象と全子孫を削除する。Undo で階層を復元できる |

作成・複製・貼り付けに成功したら、新しいルートを選択し、その親があれば展開する。子は既存の `children` の末尾に追加し、Scene のルートは既存の Handle 順で表示する。初版の UI は単一選択を使い、複数のルートを生成した場合は先頭を選択する。階層操作の入口はルート Handle の配列を扱う。 [Hierarchy の表示順](../Editor.md#hierarchy-と-inspector)

`Editor::CheckShortcutKey()` は Edit 中に Hierarchy が `Select` のとき、`Ctrl+C`／`Ctrl+V`／`Delete` を右クリックと同じ操作入口へ配送する。Copy と Delete は有効な選択があるときに受け付ける。Paste は Clipboard に内容があれば、選択中の Entity の子、選択が空なら Scene のルートに追加する。文字入力中は入力欄がキーを使う。 [Editor のショートカット](../Editor.md#ショートカット)

## 階層の取得と構築

階層の取得と構築は、Sceneの保存・復元と共用する二つの関数を使う。どちらもEditorの名前を持たない汎用APIとして全構成に公開し、`HESTIA_EDITOR`や`HESTIA_TEST`で囲まない。コマンドはこの二つを組み合わせ、操作に必要なデータとHandleを保持する。 [Sceneの切り替え](../SceneSystem.md#切り替え) ・ [保存データの型](../../../Engine/Include/Serialize/SerializedEntity.h)

| 関数 | 入力と結果 |
| --- | --- |
| `CaptureEntityHierarchies` | ルートの `EntityHandle` 配列を受け取り、子孫を含む `SerializedEntity` の配列を返す。同じ Handle は一つにまとめ、入力に祖先が含まれる Entity は祖先の子孫として取得する |
| `InstantiateEntityHierarchies` | `SerializedEntity` の配列と、各ルートの配置先の親 Handle を受け取る。空の親は Scene のルートを表す。生成したルートと全子孫の Handle を、保存データとの対応が取れる順で返す |

取得には Scene 保存と同じ Component 構成・フィールド、Local TRS、Active、Script の型 GUID とシリアライズ済みのフィールド差分を使う。Missing Script と適用できなかった Script フィールドも Scene 保存と同じ規則で引き継ぐ。元のルートが持つ親の Handle は、元の位置へ配置するコマンドが別途保持する。 [Script の保存と復元](../Serialize/ScriptSerialization.md#scene-の保存と復元)

構築時は配置先を先に照合し、Entity と親子関係、Active を確定してから Script を復元する。親への接続には保存済みの Local TRS を使う。Edit 中は Script の実体とフィールドを復元し、開始コールバックは Play の開始へ委ねる。途中で構築に失敗したときは、その操作で生成した階層を破棄し、既存階層とコマンド履歴を維持する。

## コマンドと履歴

| コマンド | Execute | Undo | Redo |
| --- | --- | --- | --- |
| `CreateEntityCmd` | 親Handleを受け取り、`ECSSystem::CreateEntity()`で作成する。子を作る場合は`TransformProcess::SetParent`で指定した親に接続する | 作成したEntityを削除する | 同じ親に作成する |
| Component のフィールド設定 | Inspector と共通の `Name` プロパティに確定した名前を設定する | 変更前の名前に戻す | 変更後の名前を再適用する |
| `DuplicateEntitiesCmd` | 元の階層を取得し、同じ操作の中で構築する。退避データ、元の親、複製側の Handle を保持する | 複製側の階層を削除する | 保持した退避データを同じ親の下に構築する |
| `PasteEntitiesCmd` | 発行時に保持した Clipboard の内容を、指定した親の下に構築する | 貼り付けた階層を削除する | 保持したデータを同じ親の下に構築する |
| `DeleteEntitiesCmd` | 削除直前に階層と親を保持し、対象ルートを子孫ごと削除する | 保持した階層を元の親の下に構築する | Undo で生成された階層を削除する |

Undo／Redo で Entity を再生成したコマンドは、削除前と再生成後のルート・子孫を対応付け、`EditorCommandHistory` の Handle 対応表を更新する。Duplicate の初回実行では元の Entity と複製先は両方とも独立している。対応表に登録するのは、同じ履歴上の Entity が再生成された場合の旧 Handle と新 Handle の組とする。 [再展開後の EntityHandle](../Editor.md#再展開後の-entityhandle)

## Copy と Paste の接続

Copy はメニューと `Ctrl+C` の共通入口から階層を取得し、取得に成功した `SerializedEntity` の配列を Editor 内の Clipboard に保存する。Copy の効果は Clipboard の更新で、World を変更する Paste をコマンド履歴に積む。

`PasteEntitiesCmd` は発行時の Clipboard の内容と貼り付け先の親を保持する。Execute で階層を構築し、生成したルートと子孫の Handle を記録する。Undo はそのルートを子孫ごと削除し、Redo はコマンドが保持するデータを同じ親の下に構築する。次の Copy で Clipboard を置き換えた後も、既存の Paste の履歴は発行時の内容を使う。

## 確認項目

- Scene Root と余白からルートを作成でき、Entity 行から子を作成できる。作成後は新しい Entity を選択し、Rename の確定と取り消しが行に反映される。
- Duplicate で子孫、Local TRS、Active、Script の編集値が同じ親の下の複製に反映される。親と子が一緒に渡された場合は、子が一度だけ生成される。
- Clipboard が空なら Paste がグレーアウトし、`Ctrl+V` でも貼り付けを発行しない。Copy した階層をルートと Entity の子の両方に貼り付けられる。別の Entity を Copy した後も、Paste の Undo／Redo は最初に貼り付けた階層を対象にする。
- `Rename → Delete → Undo Delete → Undo Rename` で、復元後の Entity の名前が Rename 前に戻る。Duplicate を Undo／Redo した後も、複製側の子孫への編集を再適用できる。
- `Delete` キーは Hierarchy の選択に配送され、Asset Browser がアクティブなときは Asset の削除操作に配送される。名前の入力中は `Ctrl+C`／`Ctrl+V`／`Delete` が入力欄内に作用する。
