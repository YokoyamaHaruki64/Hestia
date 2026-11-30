param(
    [ValidateSet('Test', 'Editor')]
    [string[]]$Configuration = @('Test', 'Editor')
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$source = Join-Path $PSScriptRoot 'TransformFacadeConsumer.cpp'
$runId = '{0}-{1}' -f (Get-Date -Format 'yyyyMMdd-HHmmss'), [guid]::NewGuid().ToString('N').Substring(0, 8)
$resultRoot = Join-Path $repositoryRoot "Test\Results\FacadeDll-$runId"
[System.IO.Directory]::CreateDirectory($resultRoot) | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (-not $installation) { throw 'Visual Studio C++ tools are unavailable' }
$developerCommand = Join-Path $installation 'Common7\Tools\VsDevCmd.bat'
$results = @()

foreach ($buildConfiguration in $Configuration) {
    $directory = Join-Path $resultRoot $buildConfiguration
    [System.IO.Directory]::CreateDirectory($directory) | Out-Null
    $binary = Join-Path $directory 'TransformFacadeConsumer.exe'
    $object = Join-Path $directory 'TransformFacadeConsumer.obj'
    $pdb = Join-Path $directory 'TransformFacadeConsumer.pdb'
    $include = Join-Path $repositoryRoot 'Engine\Include'
    $utilityInclude = Join-Path $repositoryRoot 'Utility\Include'
    $options = if ($buildConfiguration -eq 'Test') { '/MDd /Od /D_DEBUG' } else { '/MD /O2 /DNDEBUG' }
    $command = 'call "{0}" -no_logo -arch=x64 -host_arch=x64 && cl.exe /nologo /std:c++latest /EHsc /utf-8 {1} /I"{2}" /I"{3}" /I"{4}" "{5}" /Fo"{6}" /Fd"{7}" /Fe"{8}"' -f $developerCommand, $options, $repositoryRoot, $include, $utilityInclude, $source, $object, $pdb, $binary
    $compileLog = Join-Path $directory 'compile.log'
    & $env:ComSpec /d /s /c $command > $compileLog 2>&1
    $compileExitCode = $LASTEXITCODE
    if ($compileExitCode -ne 0) { throw "Consumer compile failed: $compileLog" }

    $stdout = Join-Path $directory 'stdout.log'
    $stderr = Join-Path $directory 'stderr.log'
    $process = Start-Process -FilePath $binary -WorkingDirectory $directory -WindowStyle Hidden `
        -RedirectStandardOutput $stdout -RedirectStandardError $stderr -Wait -PassThru
    $row = [ordered]@{ configuration = $buildConfiguration; compileExitCode = $compileExitCode; exitCode = $process.ExitCode; debugAssertExitCode = $null }
    if ($process.ExitCode -ne 0) { throw "Consumer failed: $stderr (exit $($process.ExitCode))" }

    if ($buildConfiguration -eq 'Test') {
        $assertError = Join-Path $directory 'assert-stderr.log'
        $assertProcess = Start-Process -FilePath $binary -ArgumentList '--assert' -WorkingDirectory $directory -WindowStyle Hidden `
            -RedirectStandardOutput (Join-Path $directory 'assert-stdout.log') -RedirectStandardError $assertError -Wait -PassThru
        $row.debugAssertExitCode = $assertProcess.ExitCode
        $assertText = [System.IO.File]::ReadAllText($assertError)
        if ($assertProcess.ExitCode -eq 0 -or $assertProcess.ExitCode -eq 99 -or $assertText -notmatch 'Transform Get requires a live Entity') {
            throw "Expected Facade Debug assertion was not observed: $assertError"
        }
    }
    $results += $row
    Write-Output "$buildConfiguration consumer PASS"
}

$results | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $resultRoot 'results.json') -Encoding utf8
Write-Output "Logs: $resultRoot"
