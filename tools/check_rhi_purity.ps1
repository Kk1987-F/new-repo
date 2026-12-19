# gate A1: public headers under include/stratum/{rhi,render} must not contain
# graphics-API-specific symbols, and must not include graphics API headers.
# Exit code 0 = pass. The script is ASCII-only on purpose: Windows PowerShell 5.1
# reads UTF-8 .ps1 files without a BOM as ANSI.
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrEmpty($root)) { $root = (Get-Location).Path }
$root = [System.IO.Path]::GetFullPath($root)

$headerFiles = @()
foreach ($dir in @('include/stratum/rhi', 'include/stratum/render')) {
    $full = Join-Path $root $dir
    if (Test-Path -LiteralPath $full) {
        $headerFiles += Get-ChildItem -LiteralPath $full -Filter *.h -File -Recurse
    }
}
if ($headerFiles.Count -eq 0) {
    Write-Host 'rhi purity: FAILED (no public headers found)'
    exit 2
}

# Case-sensitive: GLSL_Text must not be caught by gl[A-Z]\w+.
$symbolPattern = '\b(GLuint|GLint|GLenum|GLfloat|GLsizei|GLchar|VkImage|VkBuffer|VkDevice|VkPipeline|gl[A-Z]\w+|vk[A-Z]\w+)\b'
$includePattern = '#include\s*[<"](GL|glad|glew|vulkan|volk)'

function Strip-Comments([string]$text) {
    $text = [regex]::Replace($text, '/\*.*?\*/', '', [System.Text.RegularExpressions.RegexOptions]::Singleline)
    return [regex]::Replace($text, '//[^\r\n]*', '')
}

$violations = New-Object System.Collections.Generic.List[string]
foreach ($file in $headerFiles) {
    $clean = Strip-Comments ([System.IO.File]::ReadAllText($file.FullName))
    foreach ($pattern in @($symbolPattern, $includePattern)) {
        foreach ($m in [regex]::Matches($clean, $pattern)) {
            $line = ($clean.Substring(0, $m.Index) -split "`n").Count
            $rel = $file.FullName.Substring($root.Length).TrimStart('\', '/')
            $violations.Add("${rel}:${line}: $($m.Value)")
        }
    }
}

if ($violations.Count -gt 0) {
    foreach ($v in $violations) { Write-Host "PURITY VIOLATION $v" }
    exit 1
}

Write-Host 'rhi purity: OK'
exit 0
