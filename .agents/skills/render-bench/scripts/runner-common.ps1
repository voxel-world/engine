function Resolve-BenchSelections([string[]]$Scenes) {
    $labels = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($selection in $Scenes) {
        $parts = $selection.Split(':')
        if ($parts.Count -gt 2 -or $parts[0] -notmatch '^[a-z0-9-]+$') { throw "invalid scene $selection" }
        $scene = $parts[0]
        $camera = if ($parts.Count -eq 2) { $parts[1] } else { 'parked' }
        if ($camera -notmatch '^[a-z0-9-]+$' -or $camera -in @('free','fly')) { throw 'select deterministic camera' }
        $label = "$scene-$camera"
        if (-not $labels.Add($label)) { throw "duplicate scene-camera $label" }
        @{ scene = $scene; camera = $camera; label = $label }
    }
}
function Resolve-BenchExit([int[]]$Codes) {
    if ($Codes.Count -eq 0 -or @($Codes | Where-Object { $_ -notin 0..4 }).Count) { return 3 }
    foreach ($code in @(3,2,1,4)) { if ($code -in $Codes) { return $code } }
    return 0
}
