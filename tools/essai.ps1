# Essai automatique de Requiem : lance le jeu, attend la capture de l'image n° N,
# ferme le jeu, affiche le journal et convertit la capture en PNG.
#
#   powershell -File tools\essai.ps1 [-Image 300] [-Delai 60] [-PleinEcran] [-Interface] [-Sortie <dossier>]
#
# requiem.ini et HitmanBloodMoney.ini sont remis dans leur état d'avant l'essai.
param(
    [int]$Image = 300,
    [int]$Delai = 60,
    [switch]$PleinEcran,
    [switch]$Interface,
    [string]$Sortie = "$PSScriptRoot\..\essais",
    [string]$Jeu = "C:\Program Files (x86)\Steam\steamapps\common\Hitman Blood Money"
)
$ErrorActionPreference = 'Stop'
$requiem = Join-Path $Jeu 'Requiem'
$ini = Join-Path $requiem 'requiem.ini'
$journal = Join-Path $requiem 'requiem.log'
$captures = Join-Path $requiem 'captures'

if (Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue) { throw 'Le jeu tourne déjà : le fermer avant l''essai.' }

New-Item -ItemType Directory -Force $requiem, $Sortie | Out-Null
$iniAvant = if (Test-Path $ini) { [IO.File]::ReadAllBytes($ini) } else { $null }
$avant = @(Get-ChildItem $captures -Filter *.bmp -ErrorAction SilentlyContinue | ForEach-Object FullName)

Add-Type -Namespace Requiem -Name Ini -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
public static extern bool WritePrivateProfileString(string section, string cle, string valeur, string fichier);
'@
[Requiem.Ini]::WritePrivateProfileString('Capture', 'image_auto', "$Image", $ini) | Out-Null
# Le moteur se met en pause sans le premier plan : pendant l'essai, il continue.
[Requiem.Ini]::WritePrivateProfileString('Jeu', 'arriere_plan', '1', $ini) | Out-Null
# Les vidéos ne passent pas par Present : on les saute pour arriver au menu.
[Requiem.Ini]::WritePrivateProfileString('Videos', 'passer', '*', $ini) | Out-Null
# -Interface : l'interface de Requiem est ouverte sur la capture.
[Requiem.Ini]::WritePrivateProfileString('Interface', 'ouverte', $(if ($Interface) { '1' } else { '0' }), $ini) | Out-Null

# Essai en fenêtre (pas de changement de mode d'écran) sauf -PleinEcran ; HitmanBloodMoney.ini
# est remis tel quel ensuite.
$iniJeu = Join-Path $Jeu 'HitmanBloodMoney.ini'
$iniJeuAvant = [IO.File]::ReadAllBytes($iniJeu)
if (-not $PleinEcran) {
    $texte = [Text.Encoding]::Default.GetString($iniJeuAvant) -replace '(?m)^Window\s+\d+', 'Window 1'
    [IO.File]::WriteAllBytes($iniJeu, [Text.Encoding]::Default.GetBytes($texte))
}

# L'exécutable porte l'ancienne protection de Steam : lancé directement, il affiche
# « Failed to find Steam » et quitte (code -1). On le lance donc par Steam, et on le
# suit par son nom.
# Les variables SteamAppId/SteamGameId ne suffisent pas à la contenter. Steam propose deux
# options de lancement (Jouer, Configuration) : dans la fenêtre qu'il ouvre, choisir
# « Jouer » et cocher « Toujours utiliser cette option » une fois pour toutes, sinon
# l'essai attend devant cette fenêtre.
$debut = Get-Date
Start-Process 'steam://rungameid/6860'
try {
    $fin = $debut.AddSeconds($Delai)
    $vu = $false
    while ((Get-Date) -lt $fin) {
        Start-Sleep -Milliseconds 500
        $enCours = @(Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue)
        if ($enCours.Count) { $vu = $true }
        elseif ($vu -and ((Get-Date) - $debut).TotalSeconds -gt 15) { "Le jeu s'est arrêté seul."; break }
        if ((Test-Path $journal) -and (Get-Item $journal).LastWriteTime -gt $debut -and
            (Select-String -Path $journal -Pattern 'Capture ' -Quiet)) { Start-Sleep -Milliseconds 500; break }
    }
    if (-not $vu) { "Le jeu n'a pas démarré (Steam a-t-il ouvert une fenêtre ?)." }
} finally {
    Get-Process HitmanBloodMoney -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 300
    [IO.File]::WriteAllBytes($iniJeu, $iniJeuAvant)
    if ($iniAvant) { [IO.File]::WriteAllBytes($ini, $iniAvant) } else { [Requiem.Ini]::WritePrivateProfileString('Capture', 'image_auto', '0', $ini) | Out-Null }
}

'---- journal'
if (Test-Path $journal) { Get-Content $journal -Encoding UTF8 } else { '(aucun journal : Requiem n''a pas été chargé)' }

Add-Type -AssemblyName System.Drawing
Get-ChildItem $captures -Filter *.bmp -ErrorAction SilentlyContinue | Where-Object { $avant -notcontains $_.FullName } | ForEach-Object {
    $png = Join-Path $Sortie ($_.BaseName + '.png')
    $img = [Drawing.Image]::FromFile($_.FullName)
    $img.Save($png, [Drawing.Imaging.ImageFormat]::Png)
    $img.Dispose()
    "Capture : $png"
}
