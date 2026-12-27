[CmdletBinding()]
param(
    [ValidateSet('Debug', 'RelWithDebInfo', 'Release', 'MinSizeRel')]
    [string] $Configuration = 'RelWithDebInfo',
    [string] $OutDirName = '.deps/whisper'
)

$ErrorActionPreference = 'Stop'

function Build {
    trap {
        Write-Error $_ -ErrorAction 'Continue'
        exit 2
    }

    $ProjectRoot = Resolve-Path -Path "$PSScriptRoot/../.."

    foreach ( $Utility in Get-ChildItem -Path $PSScriptRoot/utils.pwsh/*.ps1 ) {
        . $Utility.FullName
    }

    Import-VCEnvironment

    # Must match the definition set in the top level CMakeLists.txt
    $Env:CXXFLAGS = '/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR'

    $WhisperBuildPath = "${ProjectRoot}/build_whisper"
    $WhisperInstallPath = "${ProjectRoot}/${OutDirName}"

    $CmakeArgs = @(
        '-G', 'Ninja'
        "-DCMAKE_BUILD_TYPE=${Configuration}"
        '-DCMAKE_C_COMPILER=cl'
        '-DCMAKE_CXX_COMPILER=cl'
        "-DCMAKE_INSTALL_PREFIX:PATH=${WhisperInstallPath}"
        # Embed debug info as compiler PDBs of static libraries are not installed
        '-DCMAKE_POLICY_DEFAULT_CMP0141=NEW'
        '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded'
        '-DBUILD_SHARED_LIBS=OFF'
        '-DWHISPER_BUILD_TESTS=OFF'
        '-DWHISPER_BUILD_EXAMPLES=OFF'
        '-DGGML_CCACHE=OFF'
        '-DGGML_NATIVE=OFF'
        '-DGGML_VULKAN=ON'
    )

    Log-Group 'Configuring whisper.cpp...'
    Invoke-External cmake -S "${ProjectRoot}/deps/whisper.cpp" -B $WhisperBuildPath @CmakeArgs

    Log-Group 'Building whisper.cpp...'
    Invoke-External cmake --build $WhisperBuildPath --parallel

    Log-Group 'Install whisper.cpp...'
    Invoke-External cmake --install $WhisperBuildPath

    # whisper-config.cmake requires the bin directory even for static builds
    New-Item -ItemType Directory -Force -Path "${WhisperInstallPath}/bin" | Out-Null
    Log-Group
}

Build
