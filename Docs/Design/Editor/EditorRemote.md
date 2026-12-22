# Editor のリモート操作

実行中のEditorへ外部のプロセスから命令を送り、UIの操作と同じ入口で実行する。ベンチマークの自動実行と、開発中の確認（シーンの切り替え、Play、Scriptの値の変更、Profilerの値の取得）に使う。

[Editor](../Editor.md) ・ [Edit／Play](../EditorPlayMode.md) ・ [Profiler](../Profiler.md) ・ [JobSystem](../JobSystem.md)

## 範囲と前提

- Editor構成だけで有効にする。Development・Shipping・Testには含めない。
- 命令は登録したものだけを受け付ける。任意のコードの実行や、ファイルの読み書きの命令は持たない。
- 命令はUIの操作と同じ入口（`Editor::RequestAction`、`Editor::OpenScene`、編集コマンドのキュー）に流し、UIで操作した場合と同じ順番・同じ条件で処理させる。リモート操作のための別の経路でWorldやSceneを変えない。
- ログを読む命令は持たない。ログはEngineの作業フォルダから見た`../Logs/`のファイルで、クライアントが直接読む。

## 構成

| 部品 | 置き場所 | 責務 |
| --- | --- | --- |
| `EditorRemote` | `Engine/Source/Editor/Remote/` | Named Pipeの受け口、受信用スレッド、要求と応答のキュー、命令の振り分け、Profilerの計測の集計 |
| `HestiaRemote.psm1` | `Tools/Editor/` | 受け口の列挙と、命令を1つ送って応答の1行を受け取る共通処理 |
| `HestiaCtl.ps1` | `Tools/Editor/` | `HestiaRemote.psm1`を使って命令を1つ送り、応答のJSONを表示する |
| `RunBenchmark.ps1` | `Tools/Benchmark/` | `HestiaRemote.psm1`を使ってベンチマークを順に回し、結果をまとめる |

`Editor`が`EditorRemote`をメンバーに持つ。Engineの`#if HESTIA_EDITOR`は増やさない。

## 受け口

- Pipeの名前は`\\.\pipe\Hestia.Editor.<プロセスID>`とする。複数のEditorを同時に起動しても名前がぶつからず、起動したスクリプトはプロセスIDから名前を決められる。手で起動したEditorには、`\\.\pipe\`の一覧から`Hestia.Editor.`で始まるものを探して接続する。
- セキュリティ記述子で、接続をEditorを起動したユーザーだけに許す。`PIPE_REJECT_REMOTE_CLIENTS`を指定し、ネットワーク越しの接続を拒否する。
- 同時に接続できるクライアントは1つとする。1行に1件のJSON（UTF-8、LF区切り）で要求を送り、同じ形で応答を受け取る。接続中は何件でも送れる。
- 受け口の作成に失敗した場合は、Warningを記録してリモート操作なしで続ける。Editorの本来の機能には影響させない。

### 要求と応答

```json
{"id": 1, "command": "scene.open", "args": {"path": "Scenes/Bench_DynamicFlat.scene"}}
{"id": 1, "ok": true, "result": {}}
{"id": 2, "ok": false, "error": "Scene can be opened only in Edit"}
```

- `id`は応答の照合にクライアントが付ける。Editorはそのまま返す。
- 解析できない行、知らない命令、引数の型の違いは、`ok: false`と理由を返す。接続は切らない。
- JSONの読み書きには既存のRapidYAMLを使う。

## スレッドと実行の位置

1. 受信用スレッドは、Pipeから1行を読み、要求をキューに積んで、メインスレッドの応答を待つ。応答を書き込んでから次の行を読む。
2. メインスレッドは`Editor::PrepareFrame`でImGuiのパネルを構築した後に、キューの要求を取り出して実行し、応答を返す。UIのボタンが押されたのと同じ位置なので、発行した要求は同じフレームの`ApplyPendingCommands`・`ProcessFileActions`・`EditorSession::ProcessRequests`で処理される。 [描画サイクル](../Editor.md#描画サイクル)
3. 終了時は、待機中のI/Oを止める通知（Overlapped I/Oとイベント）で受信用スレッドを止め、`Editor`の終了処理より前に合流する。

- メインスレッドは要求ごとに待たない。時間のかかる操作（Play、シーンの切り替え、計測）は、要求を受け付けた時点で応答し、結果は`state`や`profiler.result`で問い合わせる。
- モーダルなダイアログの表示中など、Editorのフレームが進まない間は応答しない。クライアントが待ち時間の上限を持つ。

## 命令

| 命令 | 引数 | 受け付ける状態 | 内容 |
| --- | --- | --- | --- |
| `state` | なし | 常に | 状態（`Edit`・`Play`・`Pause`）、ビルド中か、今のシーンのパス、未保存の変更の有無、Profilerのフレーム番号、ワーカー数、Game・Sceneのビューの大きさ、計測中か |
| `scene.open` | `path` | Editで、未保存の変更がない | `Editor::OpenScene`を呼ぶ。未保存の変更があると確認のダイアログが出るため、リモートからは受け付けない |
| `play` | `mode`（`play`・`stop`・`pause`） | ツールバーのボタンと同じ | `RequestAction`に`EditorState::Play`・`Edit`・`Pause`を渡す。Playは保存とビルドを挟むので、確定は`state`で確かめる |
| `script.set` | `entity`（名前）、`script`（アセットのパス）、`field`、`value` | Edit・Play | 名前で探したEntityが1つだけのときに、`SetScriptFieldCmd`を編集コマンドのキューに積む。Inspectorでの変更と同じで、Editで変えた値はPlayに入るときの保存でシーンに残り、Play中に変えた値はStopで元に戻る |
| `profiler.sample` | `frames` | Play | 受け付けた次のフレームから、指定したフレーム数を集計する。前の計測は破棄する |
| `profiler.result` | なし | 常に | 計測の結果。集計中なら`pending`、Stopなどで中断したら理由を返す |
| `profiler.timeline` | `frame`、`before`・`after`（省略時は1） | 常に | 指定フレームと前後のフレームのScopeを、Profilerの履歴から返す。履歴にないフレームは失敗にする |

### Profilerの計測

- Play中のフレームだけを対象にする。Profilerは、Play中は全履歴を記録している。
- メインスレッドが毎フレーム`Profiler::ReadHistory`で、MainとRenderが提出済み（`IsComplete`）で、GPUの値も届いた（`HasGpu`）フレームを順に取り込む。GPUの値は数フレーム遅れて届くため、要求したフレーム数がそろうまで集計を続ける。取り込みは1フレームずつ行うため、計測できるフレーム数は履歴の長さに制限されない。
- 集計する項目は、ProfilerのPerformanceパネルのグラフとHierarchyの集計に合わせる。
- Scopeの時間はスレッドごとに名前で合計し、同じ名前の入れ子は外側だけを数える。並列の処理では、待つ間に手伝ったジョブが同じ名前で入れ子になり、すべて足すと二重に数えるため。

| 分類 | 項目 | 集計 |
| --- | --- | --- |
| 時間 | フレーム時間、Main Work、Render Work、GPU Work、Main・Renderの分類ごとの時間、ECSのProcessごとの時間、GPUの区間ごとの時間、Worker Utilization、Main Job Wait | 平均と最大 |
| 件数 | Draw数、Batch数、Instance数、三角形数、カリングの件数、Shadowの描画数、Job数 | 最小と最大 |

- 件数は性能ではなく、変更の前後で描画結果が変わっていないかを確かめるために使う。動かないシーンで最小と最大が一致しない場合は、生成の途中を計測している。動くシーンでは、物体が視錐台を出入りするため件数がフレームごとに変わり、前後の比較には使えない。
- ECSの統計（Entity数など）は記録されないフレームがあるため、件数に含めない。
- 結果には計測の条件も入れる。構成、シーンのパス、ワーカー数、物理コア数と論理コア数、Game・Sceneのビューの大きさ、集計したフレームの範囲。Debug Layerの有無は、起動引数を決める`RunBenchmark.ps1`が加える。
- 結果には代表フレーム（`representativeFrame`）の番号も入れる。集計したフレームのうち、フレーム時間が平均にいちばん近いものとする。`profiler.timeline`で取り出し、平均的なフレームの中身をTimelineで見るために使う。

### Timelineの取り出し

`profiler.timeline`は、ProfilerのTimelineと同じScopeを、外部の図にできる形で返す。

- 時刻は、指定フレームのMainの開始からのµsとする。Main・Render・ワーカーは同じ時計で記録しているため、同じ時間軸に並べられる。MainのフレームNとRenderのフレームN − 1が重なる様子や、ワーカーに配られたジョブが見える。
- スレッドごと（`Main`・`Render`・`Worker 1`…）に、Scopeの配列（フレームの番号、深さ、開始、終了、名前）を返す。ワーカーのScopeは、ジョブが深さ0、ジョブの中のScopeが子になる。
- GPUの区間は、フレームごとにGPUの時計で記録しているため、CPUの時間軸には載せず、別の配列（開始と終了はフレームのGPUの時間でのµs）で返す。
- 前後のフレームは、履歴にあってMainとRenderが提出済みのものだけを載せる。応答の`frames`に、載せたフレームの番号を並べる。
- 履歴は2000フレームなので、代表フレームは集計の直後に取り出す。

## 起動引数

ワーカー数とD3D12のDebug Layerは起動時にしか決められないため、起動引数で指定する。

```
App.exe -workers 4 -nodebuglayer
```

- Engineが`GetCommandLineW`から読む。
- `-workers N`は`JobSystemConfig::workerCount`に渡す。指定がなければ自動決定とする。解析できない値はWarningを記録して自動決定にする。JobSystemはすべての構成にあるため、すべての構成で受け付ける。
- `-nodebuglayer`は、Debug Layerを有効にしないで`GraphicsSystem`を初期化する。Debug Layerは記録のCPU時間を大きく伸ばす（1ワーカーで約10倍）ため、描画のCPU時間を測るときに使う。Debug Layerを持たないShipping構成では何もしない。

## クライアント

### HestiaCtl.ps1

```
Tools\Editor\HestiaCtl.ps1 -Command state
Tools\Editor\HestiaCtl.ps1 -Command scene.open -Arguments '{"path":"Scenes/Bench_Shadow.scene"}'
Tools\Editor\HestiaCtl.ps1 -Command profiler.result -ProcessId 1234
```

- `-ProcessId`を省くと、Pipeが1つだけならそれに接続し、複数あれば一覧を表示して失敗する。
- 応答のJSONを標準出力に書く。`ok: false`、接続の失敗、待ち時間の超過では、終了コードを1にする。

### RunBenchmark.ps1

1. ビルド済みのEditor構成の`App.exe`を、指定したワーカー数で起動し、Pipeができるまで待つ。
2. シーンごとに、`scene.open`、`play`、確定の待機、ウォームアップのフレーム数の待機、`profiler.sample`、`profiler.result`の待機、代表フレームの`profiler.timeline`、`play stop`を行う。シーンの条件の変化（例：Hierarchyの回す割合）は、Play中に`script.set`で切り替えて計測を繰り返す。
3. 全シーンが終わったらウィンドウを閉じて終了を待つ。起動から終了まで、Engineのログに`Error`・`Fatal`がないことを確かめる。
4. 結果を`Build/Benchmark/<実行ID>/workers-<N>/`に条件ごとのJSONとして保存し（Timelineは`<条件>.timeline.json`に応答のまま保存する）、`Build/Benchmark/<実行ID>/Summary.md`に表をまとめる。表の時間は平均と最大、件数は最小で、フレームごとに変わった件数には`!`を付ける。
5. `-Baseline <前回の実行ID>`を渡すと、時間の平均の差分（%）を表に加え、件数が一致しない項目を表の下に列挙する。

- ワーカー数を変えた比較は、ワーカー数ごとに起動し直す。
- 既定では`-nodebuglayer`を付けて起動する。`-DebugLayer`を渡すとDebug Layerを有効にしたまま測る。Debug Layerの有無は結果の条件（`debugLayer`）に記録し、前回の実行と違うときは表の下に警告を書く。この項目がない前回の実行は、Debug Layerを有効にして測ったものとみなす。
- 起動中のEditorが閉じる確認で止まった場合は、30秒待ってから強制終了し、その旨を表示する。
- フレームレートの上限（`Application::m_unlimitedFrameRate`が`false`のとき）があるとフレーム時間が頭打ちになるため、上限なしで計測する。
- 計測する条件の一覧（シーン、ウォームアップと計測のフレーム数、`script.set`で切り替える値）は、スクリプトの中に表として持つ。
