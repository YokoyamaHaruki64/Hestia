# Logの処理・構造

[全体索引](../README.md) / [型](Types.md)

根拠: [LogSystem.cpp](../../../Engine/Source/Log/LogSystem.cpp)、[Logger.cpp](../../../Engine/Source/Log/Logger.cpp)、[LogProcess.cpp](../../../Engine/Source/Log/LogProcess.cpp)、[LogAPI.cpp](../../../Engine/Source/API/LogAPI.cpp)

## 所有と受付

LogSystemはLogProcess、書き出しthread、書き出し待ちのvectorとmutex・condition_variableを所有する。開発用構成（Editor・Development）では`../Logs`に時刻付きのtxtを作って初期化し、Shipping構成では何もしない（Loggerは未接続のまま）。出力先を作れない・開けない場合はFatalで終了する。初期化の最後にLoggerを接続し、Finalizeの最初に切り離す。

既定の書き出し待ちの上限は4096件。ファイル名はローカル時刻と100μs単位のサブ秒で作り、既存ファイルと衝突した場合だけ時刻を進めて作り直す。

Loggerはstaticの窓口で、本文、source_locationのファイル・関数・行、system_clock時刻、thread IDをLogEntryにコピーしてLogSystemへ渡す。呼び出し元文字列の借用を継続しない。未接続の`Log`／`Warning`／`Error`は何もしない。

## データの流れ

記録元 → Logger → 書き出し待ちのvector（mutex内で追加し`notify_one`） → 書き出しthread（mutex内で作業用vectorと`swap`） → LogProcess → ファイルの順。書き出しthreadは「空でない、または閉じた」までcondition_variableで眠る。書き出し待ちが上限に達している場合は新しい記録を捨てる（件数は保持しない）。ログが常に無損失になるとは保証しない。

LogProcessは取り出したまとまりを書いたあとにflushする。出力はUTCのミリ秒付き時刻、level、thread、ファイル・行・関数を持つヘッダーと、2空白で字下げした本文。本文のCR/LFを改行として扱い、NULはエスケープする。ヘッダーの制御文字やバックスラッシュもエスケープする。

## Fatal

`Logger::Fatal`は戻らない。接続中は`LogSystem::PushAndWait`で記録を上限を無視して積み、書き出しthreadがその記録まで書き終えるのを最大1秒待つ。書き出しthread自身が呼んだ場合は待たずにその場で書く。そのあと呼び出したthreadでダイアログを出し（Test構成ではダイアログの代わりに標準エラーへ本文を出す）、デバッガーが接続されていれば停止し、`TerminateProcess`で後始末をせずに終了する。

Engineは初期化の最初に`std::set_terminate`を設定し、未処理の例外を`what()`付きの本文でFatalへ渡す。

## 終了と制約

記録元を先に停止し、Logger切り離し、受付終了と`notify`、thread join、ファイルflush/closeの順に行う。残りの書き出しは書き出しthreadが閉じたあとも空になるまで続けるため、Finalize側で出し切る処理は持たない。ファイルの異常時はProcessが戻るため、永続化を保証しない。
