param([string]$file)

$lines   = [IO.File]::ReadAllLines($file)
$out     = [System.Collections.Generic.List[string]]::new()
$removed = 0

# Estados: normal, ssl_if (dentro do #ifdef SSL), ssl_else (dentro do #else do SSL)
$state   = 'normal'
$depth   = 0   # profundidade de #if aninhados dentro do bloco

foreach ($line in $lines) {
    $s = $line.TrimStart()

    switch ($state) {
        'normal' {
            if ($s -match '^#\s*(ifdef|ifndef)\s+CPPHTTPLIB_OPENSSL_SUPPORT\b') {
                # Entra no ramo SSL - comentar
                $state = 'ssl_if'
                $depth = 1
                $out.Add('// [ssl-if] ' + $line); $removed++
            } else {
                $out.Add($line)
            }
        }
        'ssl_if' {
            # Estamos dentro do ramo #ifdef SSL - comentar tudo
            if ($s -match '^#\s*(ifdef|ifndef|if)\b') { $depth++ }
            elseif ($s -match '^#\s*else\b' -and $depth -eq 1) {
                # Chegamos no #else do bloco SSL principal - agora ATIVAR o else
                $out.Add('// [ssl-else-marker] ' + $line); $removed++
                $state = 'ssl_else'
            }
            elseif ($s -match '^#\s*endif\b') {
                $depth--
                if ($depth -eq 0) {
                    # Fim do bloco SSL sem #else
                    $out.Add('// [ssl-endif] ' + $line); $removed++
                    $state = 'normal'
                } else {
                    $out.Add('// [ssl-if] ' + $line); $removed++
                }
            } else {
                $out.Add('// [ssl-if] ' + $line); $removed++
            }
        }
        'ssl_else' {
            # Estamos no ramo #else do SSL - MANTER o código (é o código sem SSL)
            if ($s -match '^#\s*(ifdef|ifndef|if)\b') { $depth++ }
            elseif ($s -match '^#\s*endif\b') {
                $depth--
                if ($depth -eq 0) {
                    # Fim do bloco SSL
                    $out.Add('// [ssl-endif] ' + $line); $removed++
                    $state = 'normal'
                } else {
                    $out.Add($line)
                }
            } else {
                $out.Add($line)  # mantém o código do ramo #else
            }
        }
    }
}

[IO.File]::WriteAllLines($file, $out)
Write-Host "[OK] Patch SSL: $removed linhas processadas de $($lines.Count) total."
