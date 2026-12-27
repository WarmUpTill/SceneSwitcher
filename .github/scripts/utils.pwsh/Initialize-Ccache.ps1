function Initialize-Ccache {
    <#
        .SYNOPSIS
            Configures ccache for the project.
        .EXAMPLE
            Initialize-Ccache -ProjectRoot $ProjectRoot
    #>

    param(
        [Parameter(Mandatory)]
        [string] $ProjectRoot
    )

    if ( ! ( Get-Command -ErrorAction SilentlyContinue ccache ) ) {
        Log-Warning 'No ccache found on the system'
        return
    }

    $Env:CCACHE_CONFIGPATH = "${ProjectRoot}/.ccache.conf"

    $Sloppiness = @(
        'include_file_mtime'
        'include_file_ctime'
        'system_headers'
        'pch_defines'
        'time_macros'
    )

    Invoke-External ccache --set-config=compiler_check=content
    Invoke-External ccache "--set-config=sloppiness=$($Sloppiness -join ',')"
    Invoke-External ccache "--set-config=cache_dir=${ProjectRoot}/.ccache"
    Invoke-External ccache "--set-config=max_size=$($Env:CCACHE_SIZE ?? '3G')"
    Invoke-External ccache --zero-stats
}
