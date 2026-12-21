# 実行中の Hestia Editor へ命令を送る共通処理。HestiaCtl.ps1 と RunBenchmark.ps1 が使う
# 命令と引数は Docs/Design/Editor/EditorRemote.md を参照

Set-StrictMode -Version Latest

$script:PipePrefix = 'Hestia.Editor.'

# 起動中の Editor の受け口からプロセスIDを集める
function Get-HestiaEditorProcessId {
    return @([System.IO.Directory]::GetFiles('\\.\pipe\') | ForEach-Object { [System.IO.Path]::GetFileName($_) } |
        Where-Object { $_.StartsWith($script:PipePrefix) } |
        ForEach-Object { [int]$_.Substring($script:PipePrefix.Length) })
}

# 命令を 1 つ送り、応答の 1 行を返す。接続の失敗と待ち時間の超過は例外にする
function Invoke-HestiaCommand {
    param(
        [Parameter(Mandatory = $true)]
        [int]$ProcessId,

        [Parameter(Mandatory = $true)]
        [string]$Command,

        # 命令の引数。JSON の object の文字列
        [string]$Arguments = '{}',

        [int]$TimeoutSeconds = 10
    )

    $pipeName = "$script:PipePrefix$ProcessId"
    $request = '{"id":1,"command":' + (ConvertTo-Json $Command -Compress) + ',"args":' + $Arguments + '}'
    $timeoutMs = $TimeoutSeconds * 1000
    $client = New-Object System.IO.Pipes.NamedPipeClientStream('.', $pipeName, [System.IO.Pipes.PipeDirection]::InOut)
    try {
        try {
            $client.Connect($timeoutMs)
        }
        catch {
            throw "Could not connect to \\.\pipe\$pipeName"
        }

        # 1 行を送り、応答の 1 行を待ち時間の上限つきで受け取る
        $encoding = New-Object System.Text.UTF8Encoding($false)
        $writer = New-Object System.IO.StreamWriter($client, $encoding)
        $writer.NewLine = "`n"
        $writer.AutoFlush = $true
        $reader = New-Object System.IO.StreamReader($client, $encoding)
        $writer.WriteLine($request)
        $pending = $reader.ReadLineAsync()
        if (-not $pending.Wait($timeoutMs)) {
            throw "No response from the Editor within $TimeoutSeconds seconds"
        }
        if ($null -eq $pending.Result) {
            throw 'The Editor closed the connection'
        }
        return $pending.Result
    }
    finally {
        $client.Dispose()
    }
}

Export-ModuleMember -Function Get-HestiaEditorProcessId, Invoke-HestiaCommand
