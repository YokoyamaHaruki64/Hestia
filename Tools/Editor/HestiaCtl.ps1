<#
.SYNOPSIS
実行中の Hestia Editor へ命令を 1 つ送り、応答の JSON を標準出力に書く。

.DESCRIPTION
Editor が開く \\.\pipe\Hestia.Editor.<プロセスID> に接続する。命令と引数は Docs/Design/Editor/EditorRemote.md を参照。
応答が ok: false のとき、接続できないとき、待ち時間を超えたときは終了コード 1 で終わる。

.EXAMPLE
Tools\Editor\HestiaCtl.ps1 -Command state
Tools\Editor\HestiaCtl.ps1 -Command scene.open -Arguments '{"path":"Scenes/Bench_Shadow.scene"}'
#>
param(
    [Parameter(Mandatory = $true)]
    [string]$Command,

    # 命令の引数。JSON の object で渡す
    [string]$Arguments = '{}',

    # 接続する Editor のプロセスID。省くと、受け口が 1 つだけならそれに接続する
    [int]$ProcessId = 0,

    [ValidateRange(1, 3600)]
    [int]$TimeoutSeconds = 10
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'HestiaRemote.psm1') -Force

function Write-Failure {
    param([string]$Message)

    [Console]::Error.WriteLine("HestiaCtl: $Message")
    exit 1
}

# 接続先を決める。複数あって指定がなければ、一覧を出して失敗する
if ($ProcessId -le 0) {
    $editors = @(Get-HestiaEditorProcessId)
    if ($editors.Count -eq 0) {
        Write-Failure 'No running Editor was found'
    }
    if ($editors.Count -gt 1) {
        Write-Failure ("Several Editors are running. Pass -ProcessId: " + ($editors -join ', '))
    }
    $ProcessId = $editors[0]
}

# 引数が JSON の object であることを送る前に確かめる
try {
    $parsed = $Arguments | ConvertFrom-Json
}
catch {
    $parsed = $null
}
if ($null -eq $parsed -or $parsed -isnot [System.Management.Automation.PSCustomObject]) {
    Write-Failure "Arguments must be a JSON object: $Arguments"
}

try {
    $response = Invoke-HestiaCommand -ProcessId $ProcessId -Command $Command -Arguments $Arguments -TimeoutSeconds $TimeoutSeconds
}
catch {
    Write-Failure $_.Exception.Message
}
Write-Output $response
if (-not ($response | ConvertFrom-Json).ok) {
    exit 1
}
exit 0
