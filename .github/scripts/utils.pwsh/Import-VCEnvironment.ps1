function Import-VCEnvironment {
    <#
        .SYNOPSIS
            Loads the x64 MSVC build environment into the current process.
        .DESCRIPTION
            Generators other than Visual Studio do not locate the MSVC toolchain on their own.
        .EXAMPLE
            Import-VCEnvironment
    #>

    if ( $Env:VSCMD_VER ) {
        return
    }

    $VSWhere = "${Env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
    $VSPath = & $VSWhere -latest -products '*' -version '[17.0,18.0)' `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath

    if ( ! $VSPath ) {
        throw 'No Visual Studio 2022 installation with C++ tools found.'
    }

    $VCVars = "${VSPath}\VC\Auxiliary\Build\vcvars64.bat"
    $Variables = cmd /c "`"${VCVars}`" >nul && set"

    if ( $LASTEXITCODE -ne 0 ) {
        throw "Failed to load MSVC environment from ${VCVars}."
    }

    $Variables | ForEach-Object {
        $Name, $Value = $_ -split '=', 2
        if ( $Name ) {
            Set-Item -LiteralPath "Env:${Name}" -Value $Value
        }
    }
}
