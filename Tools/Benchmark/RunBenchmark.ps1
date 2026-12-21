<#
.SYNOPSIS
Editor 構成の App を起動し、ベンチマークシーンを順に計測して Build/Benchmark/<実行ID>/ にまとめる。

.DESCRIPTION
事前に Editor 構成をビルドしておく（Tools\Verify\BuildSolution.cmd -Configuration Editor）。
ワーカー数ごとに App を起動し直し、条件ごとに Scene を開いて Play し、ウォームアップの後で Profiler の値を集計する。
既定では D3D12 の Debug Layer を切って起動する（-DebugLayer で有効のまま測る）。
結果は条件ごとの JSON と Summary.md に保存する。条件ごとに、Frame Time が平均に近い代表フレームと前後の Timeline も <条件>.timeline.json に保存する。-Baseline を渡すと、前回の実行との差分と件数の不一致を表に加える。
仕組みは Docs/Design/Editor/EditorRemote.md を参照。

.EXAMPLE
Tools\Benchmark\RunBenchmark.ps1
Tools\Benchmark\RunBenchmark.ps1 -Workers 1,4 -Case DynamicFlat,Shadow -Baseline 20261221-210000
#>
param(
    # ワーカー数。0 は起動引数を付けず自動決定にする。複数を渡すとワーカー数ごとに起動し直す
    # 既定は 1・4・自動。運用は自動なので、並列の効き方を少ない数と比べられるようにする
    [int[]]$Workers = @(1, 4, 0),

    # 計測する条件の名前。省くと全条件
    [string[]]$Case = @(),

    [ValidateRange(1, 100000)]
    [int]$WarmupFrames = 120,

    [ValidateRange(1, 100000)]
    [int]$Frames = 300,

    # 比べる前回の実行ID（Build/Benchmark/ の下のフォルダ名）
    [string]$Baseline = '',

    # D3D12 の Debug Layer を有効にしたまま測る。既定は -nodebuglayer で切る（記録の CPU 時間が大きく伸びるため）
    [switch]$DebugLayer,

    # 1 つの待ち（Play の確定、ウォームアップ、集計など）の上限
    [ValidateRange(10, 3600)]
    [int]$TimeoutSeconds = 300
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
Import-Module (Join-Path $repositoryRoot 'Tools\Editor\HestiaRemote.psm1') -Force

# 計測する条件。同じ Scene が続く条件は、Play を続けたまま script.set で切り替える
$generator = 'Benchmark/BenchmarkGenerator.cpp'
function New-MovingRatio {
    param([double]$Ratio)

    return @(
        @{ entity = 'Deep Chains'; script = $generator; field = 'm_movingRatio'; value = $Ratio },
        @{ entity = 'Wide Trees'; script = $generator; field = 'm_movingRatio'; value = $Ratio }
    )
}
$allCases = @(
    @{ Name = 'DynamicFlat'; Scene = 'Scenes/Bench_DynamicFlat.scene'; Set = @() },
    @{ Name = 'StaticFlat'; Scene = 'Scenes/Bench_StaticFlat.scene'; Set = @() },
    @{ Name = 'Hierarchy-Dirty0'; Scene = 'Scenes/Bench_Hierarchy.scene'; Set = (New-MovingRatio 0.0) },
    @{ Name = 'Hierarchy-Dirty10'; Scene = 'Scenes/Bench_Hierarchy.scene'; Set = (New-MovingRatio 0.1) },
    @{ Name = 'Hierarchy-Dirty100'; Scene = 'Scenes/Bench_Hierarchy.scene'; Set = (New-MovingRatio 1.0) },
    @{ Name = 'Materials'; Scene = 'Scenes/Bench_Materials.scene'; Set = @() },
    @{ Name = 'Shadow'; Scene = 'Scenes/Bench_Shadow.scene'; Set = @() }
)
$cases = @($allCases | Where-Object { $Case.Count -eq 0 -or $Case -contains $_.Name })
if ($cases.Count -eq 0) {
    throw "No case matched: $($Case -join ', '). Cases: $(($allCases | ForEach-Object { $_.Name }) -join ', ')"
}

# Summary.md の列。時間は Profiler のグラフと同じ見出しの平均と最大、件数は最小（最大と違えば印を付ける）
$timeColumns = @(
    @{ Label = 'Frame'; Key = 'Frame Time' },
    @{ Label = 'Main Work'; Key = 'Main Work' },
    @{ Label = 'ECS'; Key = 'Main/ECS' },
    @{ Label = 'Script'; Key = 'Main/Script' },
    @{ Label = 'Render Work'; Key = 'Render Work' },
    @{ Label = 'Pass Wait'; Key = 'Render/Pass Wait' },
    @{ Label = 'Build'; Key = 'Render Passes/Build' },
    @{ Label = 'Sort'; Key = 'Render Passes/Sort' },
    @{ Label = 'Record'; Key = 'Render Passes/Record' },
    @{ Label = 'GPU Work'; Key = 'GPU Work' },
    @{ Label = 'Worker Util %'; Key = 'Worker Utilization %' },
    @{ Label = 'Main Job Wait'; Key = 'Main Job Wait' }
)
$countColumns = @('Draw Calls', 'Batches', 'Instances', 'Shadow Draw Calls', 'Dynamic Visible', 'Static Visible')

$binaryDirectory = Join-Path $repositoryRoot 'Build\bin\x64\Editor'
$executable = Join-Path $binaryDirectory 'App.exe'
if (-not (Test-Path -LiteralPath $executable)) {
    throw "Build the Editor configuration first: $executable"
}
# Engine は作業フォルダから見た ../Logs にログを書く
$logDirectory = Join-Path (Split-Path $binaryDirectory -Parent) 'Logs'
$runId = Get-Date -Format 'yyyyMMdd-HHmmss'
$runRoot = Join-Path $repositoryRoot "Build\Benchmark\$runId"
[System.IO.Directory]::CreateDirectory($runRoot) | Out-Null
Write-Output "Results: $runRoot"

# 命令を送り、ok でなければ理由つきで止める
function Invoke-Editor {
    param([int]$ProcessId, [string]$Command, [hashtable]$Arguments = @{})

    $json = if ($Arguments.Count -eq 0) { '{}' } else { ConvertTo-Json $Arguments -Compress }
    $response = Invoke-HestiaCommand -ProcessId $ProcessId -Command $Command -Arguments $json -TimeoutSeconds 30 | ConvertFrom-Json
    if (-not $response.ok) {
        throw "$Command failed: $($response.error)"
    }
    return $response.result
}

# state が条件を満たすまで待つ。上限を超えたら止める
function Wait-EditorState {
    param([int]$ProcessId, [scriptblock]$Condition, [string]$Description)

    $timer = [Diagnostics.Stopwatch]::StartNew()
    while ($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
        $state = Invoke-Editor -ProcessId $ProcessId -Command 'state'
        if (& $Condition $state) {
            return $state
        }
        Start-Sleep -Milliseconds 200
    }
    throw "Timed out waiting for $Description"
}

# 1 つのワーカー数で App を起動し、全条件を計測して結果を保存する
function Measure-Workers {
    param([int]$WorkerCount, [string]$Directory)

    $started = Get-Date
    $launch = @{ FilePath = $executable; WorkingDirectory = $binaryDirectory; PassThru = $true }
    $arguments = @()
    if ($WorkerCount -gt 0) {
        $arguments += @('-workers', "$WorkerCount")
    }
    if (-not $DebugLayer) {
        $arguments += '-nodebuglayer'
    }
    if ($arguments.Count -gt 0) {
        $launch.ArgumentList = $arguments
    }
    $process = Start-Process @launch
    $null = $process.Handle
    try {
        # 受け口ができるまで待つ
        $timer = [Diagnostics.Stopwatch]::StartNew()
        while (@(Get-HestiaEditorProcessId) -notcontains $process.Id) {
            if ($process.HasExited -or $timer.Elapsed.TotalSeconds -ge $TimeoutSeconds) {
                throw 'The Editor exited or did not open the remote pipe'
            }
            Start-Sleep -Milliseconds 200
        }
        $editor = $process.Id

        foreach ($item in $cases) {
            # 進行の表示は戻り値に混ぜない
            Write-Host ("[{0}] {1}" -f $(if ($WorkerCount -gt 0) { "workers $WorkerCount" } else { 'workers auto' }), $item.Name)

            # 別の Scene なら Stop してから開き直し、Play を確定させる
            $state = Invoke-Editor -ProcessId $editor -Command 'state'
            if ($state.scene -ne $item.Scene -or $state.state -eq 'Edit') {
                if ($state.state -ne 'Edit') {
                    Invoke-Editor -ProcessId $editor -Command 'play' -Arguments @{ mode = 'stop' } | Out-Null
                    Wait-EditorState $editor { param($s) $s.state -eq 'Edit' -and -not $s.building } 'Stop' | Out-Null
                }
                Invoke-Editor -ProcessId $editor -Command 'scene.open' -Arguments @{ path = $item.Scene } | Out-Null
                $scene = $item.Scene
                Wait-EditorState $editor { param($s) $s.scene -eq $scene -and $s.state -eq 'Edit' -and -not $s.building } "opening $scene" | Out-Null
                Invoke-Editor -ProcessId $editor -Command 'play' -Arguments @{ mode = 'play' } | Out-Null
                Wait-EditorState $editor { param($s) $s.state -eq 'Play' -and -not $s.building } 'Play' | Out-Null
            }

            # 条件の値を切り替え、ウォームアップのフレームを待ってから集計する
            foreach ($set in $item.Set) {
                Invoke-Editor -ProcessId $editor -Command 'script.set' -Arguments $set | Out-Null
            }
            $warmupStart = (Invoke-Editor -ProcessId $editor -Command 'state').frame
            Wait-EditorState $editor { param($s) $s.frame -ge $warmupStart + $WarmupFrames } 'warm-up frames' | Out-Null
            Invoke-Editor -ProcessId $editor -Command 'profiler.sample' -Arguments @{ frames = $Frames } | Out-Null
            $timer = [Diagnostics.Stopwatch]::StartNew()
            do {
                Start-Sleep -Milliseconds 500
                $result = Invoke-Editor -ProcessId $editor -Command 'profiler.result'
                if ($timer.Elapsed.TotalSeconds -ge $TimeoutSeconds) {
                    throw 'Timed out waiting for the profiler sample'
                }
            } while ($result.status -eq 'pending')
            if ($result.status -ne 'done') {
                throw "Sample failed: $($result.error)"
            }
            # 起動引数で決めた条件は、ここで結果に加える
            $result.conditions | Add-Member -NotePropertyName debugLayer -NotePropertyValue ([bool]$DebugLayer)
            ConvertTo-Json $result -Depth 8 | Set-Content -LiteralPath (Join-Path $Directory "$($item.Name).json") -Encoding UTF8

            # 代表フレームと前後の Timeline を、履歴から消える前に取り出す。大きいので応答の行をそのまま保存する
            $arguments = ConvertTo-Json @{ frame = $result.representativeFrame; before = 1; after = 1 } -Compress
            $timeline = Invoke-HestiaCommand -ProcessId $editor -Command 'profiler.timeline' -Arguments $arguments -TimeoutSeconds 30
            $response = $timeline | ConvertFrom-Json
            if (-not $response.ok) {
                throw "profiler.timeline failed: $($response.error)"
            }
            [System.IO.File]::WriteAllText((Join-Path $Directory "$($item.Name).timeline.json"), $timeline)
        }

        Invoke-Editor -ProcessId $editor -Command 'play' -Arguments @{ mode = 'stop' } | Out-Null
        Wait-EditorState $editor { param($s) $s.state -eq 'Edit' -and -not $s.building } 'Stop' | Out-Null
    }
    finally {
        # 閉じる確認が出て終わらない場合は強制終了し、その旨を残す
        if (-not $process.HasExited) {
            [void]$process.CloseMainWindow()
            if (-not $process.WaitForExit(30000)) {
                Write-Warning 'The Editor did not close in 30 seconds and was killed'
                Stop-Process -Id $process.Id -Force
            }
        }
    }

    # 起動から終了までのログに Error・Fatal がないか確かめる
    $problems = @(Get-ChildItem -LiteralPath $logDirectory -File -Filter '*.txt' -ErrorAction SilentlyContinue |
        Where-Object { $_.CreationTime -ge $started.AddSeconds(-2) } |
        ForEach-Object { Select-String -LiteralPath $_.FullName -Pattern '\[(Error|Fatal)\]' -Context 0, 1 } |
        ForEach-Object { ($_.Line + ' ' + ($_.Context.PostContext -join ' ')).Trim() })
    $problems | Set-Content -LiteralPath (Join-Path $Directory 'LogProblems.txt') -Encoding UTF8
    return $problems
}

# 表の 1 つの欄。前回があれば平均の差分を % で添える
function Format-TimeCell {
    param($Times, $BaselineTimes, [string]$Key)

    $stat = $Times.PSObject.Properties[$Key]
    if ($null -eq $stat) {
        return '-'
    }
    $cell = '{0:N2} / {1:N2}' -f $stat.Value.avg, $stat.Value.max
    if ($null -ne $BaselineTimes) {
        $before = $BaselineTimes.PSObject.Properties[$Key]
        if ($null -ne $before -and $before.Value.avg -gt 0) {
            $cell += ' ({0:+0.0;-0.0;0.0}%)' -f (100.0 * ($stat.Value.avg - $before.Value.avg) / $before.Value.avg)
        }
    }
    return $cell
}

# 全ワーカー数を計測し、Summary.md を書く
$summary = New-Object System.Collections.Generic.List[string]
$summary.Add("# Benchmark $runId")
$summary.Add('')
$summary.Add("Warm-up $WarmupFrames frames, sample $Frames frames. Times are ms (avg / max). Counts show the minimum; '!' marks a count that changed between frames.")
if ($Baseline) {
    $summary.Add("Baseline: $Baseline. Percentages compare the averages; mismatched counts are listed below each table.")
}
$failed = $false
foreach ($workerCount in $Workers) {
    $label = if ($workerCount -gt 0) { "workers-$workerCount" } else { 'workers-auto' }
    $directory = Join-Path $runRoot $label
    [System.IO.Directory]::CreateDirectory($directory) | Out-Null
    try {
        # 空の配列は関数の戻り値で null になるため、配列で受け直す
        $problems = @(Measure-Workers -WorkerCount $workerCount -Directory $directory)
    }
    catch {
        Write-Warning "${label}: $($_.Exception.Message)"
        $summary.Add('')
        $summary.Add("## $label")
        $summary.Add('')
        $summary.Add("Failed: $($_.Exception.Message)")
        $failed = $true
        continue
    }

    $summary.Add('')
    $summary.Add("## $label")
    $summary.Add('')
    $header = '| Case | ' + (($timeColumns | ForEach-Object { $_.Label }) -join ' | ') + ' | ' + ($countColumns -join ' | ') + ' |'
    $summary.Add($header)
    $summary.Add('|' + (' --- |' * ($timeColumns.Count + $countColumns.Count + 1)))
    $mismatches = New-Object System.Collections.Generic.List[string]
    $conditions = $null
    $baselineDebugLayer = $null
    foreach ($item in $cases) {
        $path = Join-Path $directory "$($item.Name).json"
        if (-not (Test-Path -LiteralPath $path)) {
            continue
        }
        $result = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
        $conditions = $result.conditions
        $before = $null
        if ($Baseline) {
            $beforePath = Join-Path $repositoryRoot "Build\Benchmark\$Baseline\$label\$($item.Name).json"
            if (Test-Path -LiteralPath $beforePath) {
                $before = Get-Content -LiteralPath $beforePath -Raw | ConvertFrom-Json
                # 項目のない前回の実行は、Debug Layer を有効にしたまま測っていた
                $property = $before.conditions.PSObject.Properties['debugLayer']
                $baselineDebugLayer = if ($null -eq $property) { $true } else { [bool]$property.Value }
            }
        }

        $cells = @($item.Name)
        foreach ($column in $timeColumns) {
            $cells += Format-TimeCell $result.times $(if ($before) { $before.times } else { $null }) $column.Key
        }
        foreach ($name in $countColumns) {
            $stat = $result.counters.PSObject.Properties[$name]
            $cells += if ($null -eq $stat) { '-' } elseif ($stat.Value.min -ne $stat.Value.max) { "$($stat.Value.min)!" } else { "$($stat.Value.min)" }
        }
        $summary.Add('| ' + ($cells -join ' | ') + ' |')

        # 前回と件数が違う条件は、描画結果が変わった可能性として列挙する
        if ($before) {
            foreach ($counter in $result.counters.PSObject.Properties) {
                $previous = $before.counters.PSObject.Properties[$counter.Name]
                if ($null -eq $previous -or $previous.Value.min -ne $counter.Value.min -or $previous.Value.max -ne $counter.Value.max) {
                    $was = if ($null -eq $previous) { 'none' } else { "$($previous.Value.min)-$($previous.Value.max)" }
                    $mismatches.Add("- $($item.Name) $($counter.Name): $($counter.Value.min)-$($counter.Value.max) (baseline $was)")
                }
            }
        }
    }

    if ($conditions) {
        $summary.Add('')
        $summary.Add(("Conditions: workers {0}, physical cores {1}, logical cores {2}, Game view {3}x{4}, Scene view {5}x{6}, debug layer {7}" -f
            $conditions.workers, $conditions.physicalCores, $conditions.logicalCores,
            $conditions.gameView[0], $conditions.gameView[1], $conditions.sceneView[0], $conditions.sceneView[1],
            $(if ($DebugLayer) { 'on' } else { 'off' })))
    }
    # Debug Layer の有無が違うと描画の CPU 時間は比べられないため、表の下に明示する
    if ($null -ne $baselineDebugLayer -and $baselineDebugLayer -ne [bool]$DebugLayer) {
        $summary.Add('')
        $summary.Add("Warning: the baseline ran with debug layer $(if ($baselineDebugLayer) { 'on' } else { 'off' }). Render times are not comparable.")
    }
    if ($mismatches.Count -gt 0) {
        $summary.Add('')
        $summary.Add('Counts that differ from the baseline:')
        $summary.Add('')
        $mismatches | ForEach-Object { $summary.Add($_) }
    }
    $summary.Add('')
    if ($problems.Count -gt 0) {
        $summary.Add("Log: $($problems.Count) Error/Fatal entries. See $label/LogProblems.txt")
        $failed = $true
    }
    else {
        $summary.Add('Log: no Error or Fatal entries')
    }
}

$summaryPath = Join-Path $runRoot 'Summary.md'
$summary | Set-Content -LiteralPath $summaryPath -Encoding UTF8
Write-Output "Summary: $summaryPath"
if ($failed) {
    exit 1
}
exit 0
