function Invoke-OpenHi2TxtGit {
    param([string]$Executable, [string]$At, [string[]]$GitArguments)
    $PSNativeCommandUseErrorActionPreference = $false
    $ErrorActionPreference = 'Continue'
    $savedPrompt = $env:GIT_TERMINAL_PROMPT
    $savedInteractive = $env:GCM_INTERACTIVE
    $savedConfigCount = $env:GIT_CONFIG_COUNT
    $runtimeConfig = @()
    $normalize = $false
    $count = 0
    if ([int]::TryParse($savedConfigCount, [ref]$count) -and $count -gt 0) {
        $normalize = $true
        for ($index = 0; $index -lt $count; $index++) {
            $key = [Environment]::GetEnvironmentVariable("GIT_CONFIG_KEY_$index")
            if ($null -eq $key) { $normalize = $false; break }
            $value = [Environment]::GetEnvironmentVariable("GIT_CONFIG_VALUE_$index")
            $runtimeConfig += @('-c', "$key=$value")
        }
    }
    if (!$normalize) { $runtimeConfig = @() }
    try {
        $env:GIT_TERMINAL_PROMPT = '0'
        $env:GCM_INTERACTIVE = 'Never'
        # Preserve ordered inherited configuration, including values omitted
        # by MSBuild/CTest because they were empty; do not drop user settings.
        if ($normalize) { $env:GIT_CONFIG_COUNT = '0' }
        $lines = @(& $Executable @runtimeConfig -c credential.interactive=false `
            -c http.lowSpeedLimit=1 -c http.lowSpeedTime=15 -C $At @GitArguments 2>&1)
        $code = $LASTEXITCODE
    } finally {
        $env:GIT_TERMINAL_PROMPT = $savedPrompt
        $env:GCM_INTERACTIVE = $savedInteractive
        $env:GIT_CONFIG_COUNT = $savedConfigCount
    }
    [pscustomobject]@{ Code=$code; Text=($lines | ForEach-Object { $_.ToString() }) -join "`n" }
}

function Update-OpenHi2Txt {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string]$SourceDirectory,
        [switch]$SkipRemoteUpdate
    )
    $repo = [IO.Path]::GetFullPath((Join-Path $SourceDirectory '../..'))
    $relative = 'RetroFE/ThirdParty/openhi2txt'
    $module = Join-Path $repo $relative
    $project = Join-Path $module 'CMakeLists.txt'
    $gitCommand = Get-Command git -ErrorAction SilentlyContinue
    if (!$gitCommand) {
        if (!(Test-Path -LiteralPath $project)) { throw 'Git is required to initialize OpenHi2Txt.' }
        Write-Warning 'Git is unavailable; using the supplied OpenHi2Txt source.'
        return [pscustomobject]@{ Revision='source archive'; Updated=$false }
    }
    $git = $gitCommand.Source
    function Invoke-DependencyGit([string]$At, [string[]]$GitArguments) {
        Invoke-OpenHi2TxtGit -Executable $git -At $At -GitArguments $GitArguments
    }
    $root = Invoke-DependencyGit $repo @('rev-parse','--show-toplevel')
    if ($root.Code -ne 0 -or [IO.Path]::GetFullPath($root.Text.Trim()) -ne $repo) {
        if (!(Test-Path -LiteralPath $project)) { throw 'OpenHi2Txt source is missing from this source archive.' }
        Write-Warning 'No RetroFE Git checkout found; using the supplied OpenHi2Txt source.'
        return [pscustomobject]@{ Revision='source archive'; Updated=$false }
    }
    if (!(Test-Path -LiteralPath $project)) {
        if ($SkipRemoteUpdate) { throw 'OpenHi2Txt is uninitialized; initialize it before skipping updates.' }
        $init = Invoke-DependencyGit $repo @('submodule','update','--init','--recursive','--',$relative)
        if ($init.Code -ne 0) { throw 'Could not initialize OpenHi2Txt. Check connectivity or initialize the submodule manually.' }
    }
    $head = Invoke-DependencyGit $module @('rev-parse','HEAD')
    $moduleRoot = Invoke-DependencyGit $module @('rev-parse','--show-toplevel')
    if ($head.Code -ne 0 -or $moduleRoot.Code -ne 0 -or [IO.Path]::GetFullPath($moduleRoot.Text.Trim()) -ne [IO.Path]::GetFullPath($module)) {
        Write-Warning 'OpenHi2Txt is supplied without its Git metadata; using the local source.'
        return [pscustomobject]@{ Revision='source archive'; Updated=$false }
    }
    $revision = $head.Text.Trim()
    if ($SkipRemoteUpdate) { return [pscustomobject]@{ Revision=$revision; Updated=$false } }
    $status = Invoke-DependencyGit $module @('status','--porcelain','--untracked-files=normal')
    if ($status.Code -ne 0) { throw 'Cannot check OpenHi2Txt for local changes.' }
    if ($status.Text.Trim()) {
        Write-Warning 'OpenHi2Txt has local or nested-submodule changes; preserving the current checkout.'
        return [pscustomobject]@{ Revision=$revision; Updated=$false }
    }
    $fetch = Invoke-DependencyGit $module @('fetch','--no-tags','origin','main')
    if ($fetch.Code -ne 0) {
        Write-Warning 'Could not fetch OpenHi2Txt main; building the existing local revision.'
        return [pscustomobject]@{ Revision=$revision; Updated=$false }
    }
    $tip = Invoke-DependencyGit $module @('rev-parse','FETCH_HEAD')
    if ($tip.Code -ne 0) { throw 'Cannot resolve the fetched OpenHi2Txt main revision.' }
    $target = $tip.Text.Trim()
    if ($target -ne $revision) {
        $ancestry = Invoke-DependencyGit $module @('merge-base','--is-ancestor',$revision,$target)
        if ($ancestry.Code -eq 1) {
            Write-Warning 'OpenHi2Txt has local commits or diverged history; preserving the current checkout.'
            return [pscustomobject]@{ Revision=$revision; Updated=$false }
        }
        if ($ancestry.Code -ne 0) { throw 'Cannot verify the OpenHi2Txt update ancestry.' }
        $checkout = Invoke-DependencyGit $module @('checkout','--detach',$target)
        if ($checkout.Code -ne 0) { throw 'Could not switch OpenHi2Txt to fetched main; no forced checkout was attempted.' }
    }
    $nested = Invoke-DependencyGit $module @('submodule','update','--init','--recursive')
    if ($nested.Code -ne 0) {
        # The old dependency revisions are already available locally. Restore
        # the previous usable selection if a newly required download failed.
        $restore = Invoke-DependencyGit $module @('checkout','--detach',$revision)
        $restoreNested = Invoke-DependencyGit $module @('submodule','update','--init','--recursive','--no-fetch')
        if ($restore.Code -ne 0 -or $restoreNested.Code -ne 0) { throw 'OpenHi2Txt dependency update failed; inspect the submodule before building.' }
        Write-Warning 'OpenHi2Txt nested dependency update failed; restored the previous local revision.'
        return [pscustomobject]@{ Revision=$revision; Updated=$false }
    }
    [pscustomobject]@{ Revision=$target; Updated=($target -ne $revision) }
}
