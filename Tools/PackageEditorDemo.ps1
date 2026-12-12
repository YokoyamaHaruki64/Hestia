<#
.SYNOPSIS
Editor|x64 のビルド成果物からデモ配布フォルダを生成する。
.PARAMETER GameRoot
ゲームプロジェクトのルート。省略時は Hestia の Sandbox。
.PARAMETER OutputDir
新規作成する配布フォルダ。既存のファイルやフォルダは上書きしない。
.PARAMETER IncludeLayout
ゲーム側に EditorLayout.ini があれば同梱する。
.EXAMPLE
.\Tools\PackageEditorDemo.ps1 -OutputDir .\Build\EditorDemo
#>
[CmdletBinding()]
param(
    [ValidateNotNullOrEmpty()]
    [string]$GameRoot,
    [Parameter(Mandatory)]
    [ValidateNotNullOrEmpty()]
    [string]$OutputDir,
    [switch]$IncludeLayout
)

$ErrorActionPreference = 'Stop'

# Sandbox と外部 SDK ゲームでは Editor バイナリの出力ルートが異なる
$hestiaRoot = Split-Path -Parent $PSScriptRoot
$sandboxRoot = Join-Path $hestiaRoot 'Sandbox'
if (-not $PSBoundParameters.ContainsKey('GameRoot')) {
    $GameRoot = $sandboxRoot
}
$GameRoot = (Get-Item -LiteralPath $GameRoot).FullName
$binaryRoot = $GameRoot
if ($GameRoot -eq $sandboxRoot) {
    $binaryRoot = $hestiaRoot
}
$binaryDir = Join-Path $binaryRoot 'Build/bin/x64/Editor'
$OutputDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)
$OutputDir = [IO.Path]::GetFullPath($OutputDir).TrimEnd('\', '/')
if (Test-Path -LiteralPath $OutputDir) {
    throw "配布先には新規フォルダを指定してください: $OutputDir"
}

# 出力を作成する前に必須ファイルとコピー元ディレクトリを確認する
$assets = Join-Path $GameRoot 'Assets'
$builtinAssets = Join-Path $hestiaRoot 'BuiltinAssets'
$icon = Join-Path $hestiaRoot 'EditorIcon/AssetBrowserIcons.png'
$requiredBinaries = 'App.exe', 'Engine.dll', 'Game.dll', 'dxcompiler.dll', 'dxil.dll', 'assimp-vc145-mt.dll'
$files = @($requiredBinaries | ForEach-Object { Join-Path $binaryDir $_ })
foreach ($path in ($files + $icon)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "必須ファイルが見つかりません: $path"
    }
}
foreach ($path in @($assets, $builtinAssets)) {
    if (-not (Test-Path -LiteralPath $path -PathType Container)) {
        throw "必須フォルダが見つかりません: $path"
    }
    if ($OutputDir.StartsWith("$path\", [StringComparison]::OrdinalIgnoreCase)) {
        throw "コピー元の外に配布先を指定してください: $OutputDir"
    }
}

$license = Join-Path $binaryDir 'Assimp-LICENSE.txt'
if (Test-Path -LiteralPath $license -PathType Leaf) {
    $files += $license
}

# コピーが完了してから指定名へ移動し、途中の成果物を配布先に残さない
$parent = Split-Path -Parent $OutputDir
$staging = Join-Path $parent ('.EditorDemo-' + [guid]::NewGuid().ToString('N'))
$null = [IO.Directory]::CreateDirectory($parent)
$null = New-Item -Path $staging -ItemType Directory
try {
    Copy-Item -LiteralPath $files -Destination $staging

    # Script ソースと .meta は保持し、開発ビルドの中間成果物だけ除外する
    foreach ($source in @($assets, $builtinAssets)) {
        $destination = Join-Path $staging (Split-Path -Leaf $source)
        & robocopy.exe $source $destination /E /XJ /R:0 /W:0 /NFL /NDL /NJH /NJS /NP /XF '*.pdb' '*.lib' '*.exp' '*.orig' '*.inputs' 'Game_raw.*' 'Game.vcxproj'
        if ($LASTEXITCODE -ge 8) {
            throw "アセットのコピーに失敗しました (robocopy $LASTEXITCODE): $source"
        }
    }

    $iconDir = [IO.Directory]::CreateDirectory((Join-Path $staging 'EditorIcon'))
    Copy-Item -LiteralPath $icon -Destination $iconDir.FullName
    $layout = Join-Path $GameRoot 'ProjectSettings/EditorLayout.ini'
    if ($IncludeLayout -and (Test-Path -LiteralPath $layout -PathType Leaf)) {
        $settingsDir = [IO.Directory]::CreateDirectory((Join-Path $staging 'ProjectSettings'))
        Copy-Item -LiteralPath $layout -Destination $settingsDir.FullName
    }

    # ゲームルートと SDK ルートをどちらも App.exe のディレクトリから解決する
    [IO.File]::WriteAllText((Join-Path $staging 'HestiaPaths.txt'), ".`n.`n", [Text.UTF8Encoding]::new($false))
    [IO.Directory]::Move($staging, $OutputDir)
}
finally {
    if (Test-Path -LiteralPath $staging -PathType Container) {
        Remove-Item -LiteralPath $staging -Recurse -Force
    }
}

Write-Output $OutputDir
