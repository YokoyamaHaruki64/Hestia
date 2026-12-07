# WinFileSystem の設計

`WinFileSystem` は Utility の静的関数群として、Windows のファイル選択、ディレクトリ操作、ファイル出力を共通化する。Editor はファイル選択と Asset Browser の操作に使う。Engine と MetaTool は Asset や .meta の書き出しに同じ入口を使う。 [公開シグネチャ](../../Utility/Include/WinFileSystem.h) ・ [Asset Browser](Editor/AssetBrowser.md)

## 初期化と呼び出し結果

`Init(HWND owner, ErrorReporter reportError)` はダイアログの親ウィンドウとエラー出力関数を保持する。Engine はメイン HWND と既存の Logger に渡す関数を登録する。MetaTool などは `Init(nullptr, reportError)` で標準エラー出力につなぐ。ダイアログと Explorer 操作で使う COM の初期化・終了は呼び出し元の既存のライフサイクルに従う。 [App の COM 初期化](../../Application/Source/Window.cpp)

`ErrorReporter` は UTF-8 のメッセージを `std::string_view` で受け取る。WinFileSystem は操作の失敗時に Win32 のエラーコードまたは COM の `HRESULT` を取得し、対象パスと原因を同期で通知する。失敗した書き込みの一時ファイルなど、操作内で作った資源は関数内で片付ける。

操作の戻り値は `bool` とし、成功時に `true` を返す。結果を返す操作は出力引数を成功時に更新する。`ShowDialog` をキャンセルした場合はログを出さず `false` を返す。呼び出し元では、Asset の移動や Scene の保存など、成立しなかった上位の操作をログに出す。

## パス操作

| 関数 | 契約 |
| --- | --- |
| `ShowDialog(mode, initialDirectory, extensions, selectedPath)` | 開く・保存を切り替え、選択した物理ファイルの絶対パスを返す。拡張子は先頭のドットを含まないものを渡す。Asset ルート内かの確認と相対パスへの変換は Editor が行う |
| `ListDirectories(root, directories)` | 配下の実フォルダを再帰的に列挙し、root 相対パスを配列で返す。root の要素は含めない |
| `ExistsItem(path, exists)` | 確認の成否を戻り値、存在の有無を出力引数に返す。正常に確認した結果、項目が存在しないときは `true` と `exists = false` |
| `CreateFolder(path)` | 必要な親階層を含めて作成する。同じパスにフォルダがあれば成功とする |
| `DeleteItem(path, mode)` | 既定の `Recycle` はファイルまたはフォルダを中身ごとゴミ箱へ移す。`EmptyFolderOnly` は空フォルダだけを削除し、フォルダ作成の Undo に使う |
| `CopyItem(from, to)` | ファイルまたはフォルダ一式をコピーする。フォルダは階層と内容を保持する。コピー先が使用済みの場合は失敗とする |
| `MoveItem(from, to)` | ファイルまたはフォルダを移動する。別の既存項目と衝突した場合は失敗とする |
| `RenameItem(path, newName)` | 拡張子込みの項目名を受け、同じ親フォルダ内の `MoveItem` として扱う。大文字小文字だけの改名も扱う |
| `ShowInExplorer(path)` | Explorer でファイルを選択する。フォルダを渡した場合はその場所を開く |

ゴミ箱への移動は `IFileOperation` の実行結果と中断の有無を確認する。Asset Browser の確認ダイアログは Editor が出し、確定後の移動を WinFileSystem が行う。フォルダ作成の Undo は空フォルダに対する削除を使う。 [Asset とフォルダの削除](Editor/AssetBrowser.md#asset-とフォルダの削除) ・ [Windows のファイル操作](https://learn.microsoft.com/ja-jp/windows/win32/api/shobjidl_core/nf-shobjidl_core-ifileoperation-setoperationflags)

## ファイルの書き出し

`WriteFile(path, replaceExisting, writer, context)` は、`CreateFolder` で親フォルダを準備し、保存先と同じフォルダに一時ファイルを開く。`FileWriter` は `std::ostream&` と `const void* context` を受け取り、出力に成功したら `true` を返す。呼び出しは同期し、呼び出し元が関数ポインタとデータ型を対応させる。

書き込みと `close()` が成功した後、一時ファイルを保存先へ反映する。`replaceExisting` が `true` なら既存ファイルの置き換えを許す。`false` なら使用済みの保存先で失敗する。書き込み・確定に失敗した場合は一時ファイルを片付ける。

| 書き出し対象 | 接続する処理 |
| --- | --- |
| Scene・Prefab・Material | Serializer が作った `ryml::Tree` を共通の `WriteYaml` に渡す。通常保存と ModelImporter の YAML 出力で共用する |
| .meta | AssetMetadata が作った `ryml::Tree` を同じ `WriteYaml` に渡し、新規作成として保存する。MetaTool からも同じ処理を使う |
| Mesh | Mesh Serializer の書き込み関数に Mesh を渡し、ヘッダーと頂点・Index・SubMesh の配列を順に出力する |

YAML のストリーム出力関数は Utility の RapidYAML 周辺に置く。ファイル確定は WinFileSystem に集約し、現行の `YamlWriter` を廃止する。保存用の Tree を組む処理と YAML の読み込みは既存の入口を使う。 [現行の YAML 入出力](../../Engine/Source/Serialize/YamlFile.cpp) ・ [現行のメタデータ処理](../../Engine/Source/Asset/AssetMetadata.cpp)
