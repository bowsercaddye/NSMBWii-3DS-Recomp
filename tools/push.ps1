# One-step commit and push of the current branch.
#   push                   shows the changes and asks for a description
#   push what you changed  uses that as the description, without asking
param([Parameter(ValueFromRemainingArguments = $true)][string[]]$Message)
$root = Split-Path $PSScriptRoot
Set-Location $root

function Stop-Push($text) { Write-Host "`nNOT PUSHED: $text" -ForegroundColor Red; exit 1 }

# Git for Windows knows the GitHub login. devkitPro's own git, which its
# installer can put first in PATH, does not and cannot push.
$gfw = @("$env:ProgramFiles\Git\cmd", "$env:LOCALAPPDATA\Programs\Git\cmd") | Where-Object { Test-Path "$_\git.exe" } | Select-Object -First 1
if ($gfw) { $env:PATH = "$gfw;$env:PATH" }
if (!(Get-Command git -ErrorAction SilentlyContinue)) { Stop-Push 'git is not installed: https://git-scm.com/' }
$branch = git branch --show-current
if (!$branch) { Stop-Push 'no branch is checked out (git switch <branch>)' }
$gitdir = git rev-parse --git-dir
foreach ($f in 'MERGE_HEAD', 'rebase-merge', 'rebase-apply') {
    if (Test-Path (Join-Path $gitdir $f)) { Stop-Push 'a merge or rebase is unfinished; finish or abort it first' }
}

git add -A
if ($LASTEXITCODE) { Stop-Push 'git add failed' }
$files = @(git -c core.quotepath=off diff --cached --name-only --no-renames --diff-filter=d)

# .gitignore already leaves out the game and what is made from it. This is for
# what it does not know by name: anything big is almost surely one of those.
$bad = @($files | Where-Object {
    $_ -match '\.(iso|wbfs|rvz|gcm|ciso|cia|cxi|3dsx|elf|dol|rel|arc|brsar|sav)$' -or
    ((Test-Path -LiteralPath $_) -and (Get-Item -LiteralPath $_ -Force).Length -gt 5MB) })
if ($bad) {
    git reset -q
    $bad | ForEach-Object { Write-Host "  $_" -ForegroundColor Yellow }
    Stop-Push 'these look like game data or builds. Move them away or add them to .gitignore.'
}

git diff --cached --quiet
if ($LASTEXITCODE) {
    Write-Host "Changes on ${branch}:" -ForegroundColor Cyan
    git --no-pager diff --cached --stat
    $text = ($Message -join ' ').Trim()
    if (!$text) {
        $text = "$(Read-Host "`nWhat did you change? (empty = cancel)")".Trim()
        if (!$text) { git reset -q; Stop-Push 'cancelled, your files are untouched' }
    }
    git commit -q -m $text
    if ($LASTEXITCODE) { Stop-Push 'git commit failed' }
} else {
    Write-Host 'Nothing new to commit.'
}

# Take in what others pushed to this branch first.
git fetch -q origin
if ($LASTEXITCODE) { Stop-Push 'cannot reach GitHub. Your commit is kept: run push again later.' }
git show-ref --verify --quiet "refs/remotes/origin/$branch"
if ($LASTEXITCODE -eq 0 -and [int](git rev-list --count "HEAD..origin/$branch") -gt 0) {
    Write-Host 'Adding the newer commits from GitHub...'
    git rebase -q "origin/$branch"
    if ($LASTEXITCODE) {
        git rebase --abort
        Stop-Push "your changes conflict with newer ones on GitHub. Your commit is kept; run: git pull --rebase origin $branch"
    }
}

if ((git rev-parse HEAD) -eq (git rev-parse -q --verify "refs/remotes/origin/$branch")) {
    Write-Host 'GitHub already has everything.' -ForegroundColor Green
    exit 0
}
git push -q -u origin $branch
if ($LASTEXITCODE) { Stop-Push 'GitHub refused it (see above). Your commit is kept: run push again.' }
Write-Host "`nPUSHED $(git log -1 --format='%h %s') to $branch" -ForegroundColor Green
$url = (git remote get-url origin) -replace '\.git$'
if ($url -like 'https://github.com/*') { "  $url/tree/$branch" }
exit 0
