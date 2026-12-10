param([Parameter(Mandatory)][string]$WorkDirectory)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../cmake/UpdateOpenHi2Txt.ps1"
$run = Join-Path $WorkDirectory ([guid]::NewGuid().ToString('N'))
$upstream = Join-Path $run 'upstream'
$repo = Join-Path $run 'repo'
$source = Join-Path $repo 'RetroFE/Source'
$module = Join-Path $repo 'RetroFE/ThirdParty/openhi2txt'
New-Item -ItemType Directory -Force -Path $upstream,$source | Out-Null
function Invoke-FixtureGit([string]$At, [string[]]$ArgsList) {
    $options = @('-c','user.name=DependencyTest','-c','user.email=dependency@example.invalid',
        '-c','commit.gpgsign=false','-c','protocol.file.allow=always')
    $result = Invoke-OpenHi2TxtGit -Executable (Get-Command git).Source -At $At -GitArguments ($options + $ArgsList)
    if ($result.Code -ne 0) { throw "Fixture Git failed: $($result.Text)" }
    $result.Text
}
function Require([bool]$Condition, [string]$Message) { if (!$Condition) { throw $Message } }
$savedProtocol = $env:GIT_ALLOW_PROTOCOL
try {
    $env:GIT_ALLOW_PROTOCOL = 'file'
    $null = Invoke-FixtureGit $upstream @('init')
    $null = Invoke-FixtureGit $upstream @('symbolic-ref','HEAD','refs/heads/main')
    Set-Content -LiteralPath (Join-Path $upstream 'CMakeLists.txt') -Value '# baseline'
    $null = Invoke-FixtureGit $upstream @('add','CMakeLists.txt')
    $null = Invoke-FixtureGit $upstream @('commit','-m','baseline')
    $baseline = (Invoke-FixtureGit $upstream @('rev-parse','HEAD')).Trim()
    $null = Invoke-FixtureGit $repo @('init')
    $null = Invoke-FixtureGit $repo @('submodule','add','-b','main',$upstream,'RetroFE/ThirdParty/openhi2txt')
    $null = Invoke-FixtureGit $repo @('commit','-am','register-dependency')

    Add-Content -LiteralPath (Join-Path $upstream 'CMakeLists.txt') -Value '# upstream advance'
    $null = Invoke-FixtureGit $upstream @('commit','-am','advance')
    $latest = (Invoke-FixtureGit $upstream @('rev-parse','HEAD')).Trim()
    $result = Update-OpenHi2Txt -SourceDirectory $source
    Require ($result.Updated -and $result.Revision -eq $latest) 'Did not fetch/advance to upstream main'

    # Uninitialized clone follows the new remote main, not just the older parent pin.
    $clone = Join-Path $run 'clone'
    $null = Invoke-FixtureGit $run @('clone',$repo,$clone)
    $cloneSource = Join-Path $clone 'RetroFE/Source'
    New-Item -ItemType Directory -Force -Path $cloneSource | Out-Null
    $initialized = Update-OpenHi2Txt -SourceDirectory $cloneSource
    Require ($initialized.Revision -eq $latest) 'Fresh submodule initialization did not select latest main'

    $null = Invoke-FixtureGit $module @('checkout','--detach',$baseline)
    $skipped = Update-OpenHi2Txt -SourceDirectory $source -SkipRemoteUpdate
    Require ($skipped.Revision -eq $baseline) 'Skip-update option changed the pin'

    $edit = Join-Path $module 'CMakeLists.txt'
    Set-Content -LiteralPath $edit -Value '# keep local edit'
    $dirty = Update-OpenHi2Txt -SourceDirectory $source
    Require ($dirty.Revision -eq $baseline -and (Get-Content $edit -Raw).Contains('keep local edit')) 'Local edit was changed'
    $null = Invoke-FixtureGit $module @('checkout','--','CMakeLists.txt')

    $null = Invoke-FixtureGit $module @('remote','set-url','origin',(Join-Path $run 'unavailable'))
    $offline = Update-OpenHi2Txt -SourceDirectory $source
    Require ($offline.Revision -eq $baseline) 'Unavailable remote did not preserve usable checkout'
    $null = Invoke-FixtureGit $module @('remote','set-url','origin',$upstream)

    Add-Content -LiteralPath $edit -Value '# local-only commit'
    $null = Invoke-FixtureGit $module @('commit','-am','local-work')
    $localHead = (Invoke-FixtureGit $module @('rev-parse','HEAD')).Trim()
    $diverged = Update-OpenHi2Txt -SourceDirectory $source
    Require ($diverged.Revision -eq $localHead) 'Local-only commit was replaced'
    Write-Host 'OpenHi2Txt update checks passed: latest main, fresh initialization, skip, local edits, offline fallback and local commits.'
} finally {
    $env:GIT_ALLOW_PROTOCOL = $savedProtocol
}
