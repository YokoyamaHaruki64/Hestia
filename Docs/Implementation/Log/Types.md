# Logの型

[処理・構造](README.md)

| 型 | 責務・契約 | 定義 |
| --- | --- | --- |
| `LogLevel` | Log、Warning、Error、Fatalの重要度 | [LogData.h](../../../Engine/Include/Log/LogData.h) |
| `LogSettings` | 出力pathと書き出し待ちの上限。空path・上限0は契約違反（`assert`） | 同上 |
| `LogEntry` | 本文・呼出位置文字列・時刻・level・thread IDを値で保持する一件の記録 | 同上 |
| `Logger` | staticの記録窓口と現在のLogSystemへの接続を管理。LogEntryを作ってLogSystemへ渡す。`Fatal`は`[[noreturn]]` | [Logger.h](../../../Engine/Include/Log/Logger.h) |
| `LogProcess` | ofstreamを所有。spanのLogEntryを整形して追記出力し、まとまりごとにflushする。Finalizeでclose | [LogProcess.h](../../../Engine/Include/Log/LogProcess.h) |
| `LogSystem` | 書き出し待ちのvector・mutex・condition_variableと書き出しthreadを所有し、Loggerを接続する。Initialize / Finalizeは管理threadで直列に呼ぶ | [LogSystem.h](../../../Engine/Include/Log/LogSystem.h) |
| `LogAPI` | DLL境界のログ受付入口。Systemへの接続を初期化・解除し、記録をログ側へ渡す | [LogAPI.h](../../../Engine/Include/API/LogAPI.h) |

記録の追加と取り出しは同じmutexで排他するが、Initialize / Finalizeと記録を自由に競合させられるわけではない。終了時は記録元を先に停止する。

`LogAPI` は `Log`／`Warning`／`Error` の関数ポインタを公開する（Gameには`Fatal`を公開しない）。`Initialize` で Engine 内の `Logger` に接続し、`Finalize` でポインタを `nullptr` に戻す。Game 側の `HestiaGame::Logger` は呼び出し位置を補い、接続済みの関数を呼ぶ。 [GameLogger.h](../../../GameCore/Include/API/GameLogger.h)
