# Log

`HestiaGame::Logger` にメッセージを渡すと、呼び出し元のファイル・関数・行を添えて記録する。

| 操作 | API |
| --- | --- |
| 通常の診断情報を記録する | `Log(message)` |
| 続行できる問題を記録する | `Warning(message)` |
| 操作の失敗を記録する | `Error(message)` |
| 致命的な問題を記録する | `Fatal(message)` |

各操作のメッセージは `std::string_view`。ファイルログは `Editor` と `Development` で有効。 [Logger の公開ヘッダー](../../GameCore/Include/Facade/GameLogger.h) ・ [構成ごとのログ設定](../Design/SDK/Specification.md#sdk-参照とビルド)
