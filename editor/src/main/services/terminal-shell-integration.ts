import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

export interface PreparedTerminalShell {
  args: string[];
  env: Record<string, string>;
  integrationExpected: boolean;
  dispose(): void;
}

// Keep PATH scoped to the PTY and its descendants. Windows environment names
// are case-insensitive; do not leave competing Path and PATH entries.
export function prependTerminalPath(env: Record<string, string>, directory: string): void {
  const windows = process.platform === 'win32';
  const key =
    windows && env.PATH === undefined
      ? Object.keys(env).find((name) => name.toUpperCase() === 'PATH')
      : 'PATH';
  const existing = env[key ?? 'PATH'] ?? '';
  if (windows) {
    for (const name of Object.keys(env)) if (name.toUpperCase() === 'PATH') delete env[name];
  }
  const compare = (value: string) => (windows ? value.toLowerCase() : value);
  env.PATH = [
    directory,
    ...existing
      .split(path.delimiter)
      .filter((entry) => entry && compare(entry) !== compare(directory)),
  ].join(path.delimiter);
}

export function prepareTerminalShell(
  shell: string,
  env: Record<string, string>,
  cliDirectory?: string,
): PreparedTerminalShell {
  if (cliDirectory) prependTerminalPath(env, cliDirectory);
  try {
    const executable = path.basename(shell).toLowerCase();
    if (executable === 'bash' || executable === 'bash.exe') return prepareBash(env, cliDirectory);
    if (executable === 'zsh' || executable === 'zsh.exe') return prepareZsh(env, cliDirectory);
    if (
      executable === 'pwsh' ||
      executable === 'pwsh.exe' ||
      executable === 'powershell' ||
      executable === 'powershell.exe'
    ) {
      return preparePowerShell(env, cliDirectory);
    }
  } catch {
    // Shell integration is an optional enhancement; terminal startup must remain fail-open.
  }
  return { args: [], env, integrationExpected: false, dispose() {} };
}

// User startup files may replace PATH entirely. Restore the editor's CLI
// precedence after sourcing them, without changing user configuration files.
function shellCliPath(directory?: string): string {
  if (!directory) return '';
  return `if [ "\${PATH%%:*}" != ${shellQuote(directory)} ]; then export PATH=${shellQuote(directory)}\${PATH:+:$PATH}; fi\nhash -r\n`;
}

function prepareBash(env: Record<string, string>, cliDirectory?: string): PreparedTerminalShell {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-terminal-bash-'));
  try {
    const rcFile = path.join(directory, 'bashrc');
    const homeRc = env.HOME ? path.join(env.HOME, '.bashrc') : '';
    const sourceLine = homeRc
      ? `if [ -f ${shellQuote(homeRc)} ]; then . ${shellQuote(homeRc)}; fi\n`
      : '';
    fs.writeFileSync(
      rcFile,
      `${sourceLine}PS0=$'\\e]633;C\\a'\${PS0-}\n__noveltea_url_path() {\n  local LC_ALL=C __noveltea_value="$1" __noveltea_char __noveltea_hex\n  REPLY=\n  while [ -n "$__noveltea_value" ]; do\n    __noveltea_char=\${__noveltea_value%"\${__noveltea_value#?}"}\n    __noveltea_value=\${__noveltea_value#?}\n    case "$__noveltea_char" in\n      [A-Za-z0-9._~/-]) REPLY+="$__noveltea_char" ;;\n      *) printf -v __noveltea_hex '%%%02X' "'$__noveltea_char"; REPLY+="$__noveltea_hex" ;;\n    esac\n  done\n}\n__noveltea_prompt_command() {\n  local __noveltea_status=$?\n  __noveltea_url_path "$PWD"\n  printf '\\033]633;D;%s\\007' "$__noveltea_status"\n  printf '\\033]7;file://%s%s\\007' "\${HOSTNAME-}" "$REPLY"\n  printf '\\033]633;A\\007'\n  return "$__noveltea_status"\n}\nif declare -p PROMPT_COMMAND 2>/dev/null | grep -q 'declare -a'; then\n  PROMPT_COMMAND=(__noveltea_prompt_command "\${PROMPT_COMMAND[@]}")\nelse\n  PROMPT_COMMAND="__noveltea_prompt_command\${PROMPT_COMMAND:+;$PROMPT_COMMAND}"\nfi\n`,
      { encoding: 'utf8', mode: 0o600 },
    );
    fs.appendFileSync(rcFile, shellCliPath(cliDirectory), 'utf8');
    return disposablePreparedShell(['--rcfile', rcFile, '-i'], env, directory);
  } catch (error) {
    fs.rmSync(directory, { recursive: true, force: true });
    throw error;
  }
}

function prepareZsh(env: Record<string, string>, cliDirectory?: string): PreparedTerminalShell {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), 'noveltea-terminal-zsh-'));
  try {
    const originalZdotdir = env.ZDOTDIR ?? env.HOME ?? '';
    const originalZshenv = originalZdotdir ? path.join(originalZdotdir, '.zshenv') : '';
    const sourceUserStartup = (name: string) =>
      `typeset -gx ZDOTDIR="\${__NOVELTEA_USER_ZDOTDIR-}"\nif [[ -n "$ZDOTDIR" && -f "$ZDOTDIR/${name}" ]]; then source "$ZDOTDIR/${name}"; fi\ntypeset -gx __NOVELTEA_USER_ZDOTDIR="\${ZDOTDIR:-\${HOME-}}"\ntypeset -gx ZDOTDIR=${shellQuote(directory)}\n`;
    fs.writeFileSync(
      path.join(directory, '.zshenv'),
      `typeset -gx ZDOTDIR=${shellQuote(originalZdotdir)}\n${originalZshenv ? `if [[ -f ${shellQuote(originalZshenv)} ]]; then source ${shellQuote(originalZshenv)}; fi\n` : ''}typeset -gx __NOVELTEA_USER_ZDOTDIR="\${ZDOTDIR:-\${HOME-}}"\ntypeset -gx ZDOTDIR=${shellQuote(directory)}\n`,
      { encoding: 'utf8', mode: 0o600 },
    );
    fs.appendFileSync(path.join(directory, '.zshenv'), shellCliPath(cliDirectory), 'utf8');
    fs.writeFileSync(
      path.join(directory, '.zprofile'),
      sourceUserStartup('.zprofile') + shellCliPath(cliDirectory),
      {
        encoding: 'utf8',
        mode: 0o600,
      },
    );
    fs.writeFileSync(
      path.join(directory, '.zshrc'),
      `${sourceUserStartup('.zshrc')}autoload -Uz add-zsh-hook\n__noveltea_url_path() {\n  local LC_ALL=C __noveltea_value="$1" __noveltea_char __noveltea_hex\n  REPLY=\n  while [[ -n "$__noveltea_value" ]]; do\n    __noveltea_char=\${__noveltea_value%"\${__noveltea_value#?}"}\n    __noveltea_value=\${__noveltea_value#?}\n    case "$__noveltea_char" in\n      [A-Za-z0-9._~/-]) REPLY+="$__noveltea_char" ;;\n      *) printf -v __noveltea_hex '%%%02X' "'$__noveltea_char"; REPLY+="$__noveltea_hex" ;;\n    esac\n  done\n}\n__noveltea_preexec() { print -n -- $'\\e]633;C\\a' }\n__noveltea_precmd() {\n  local __noveltea_status=$?\n  __noveltea_url_path "$PWD"\n  print -n -- $'\\e]633;D;'"$__noveltea_status"$'\\a'\n  print -n -- $'\\e]7;file://'"\${HOST-}""$REPLY"$'\\a'\n  print -n -- $'\\e]633;A\\a'\n}\nadd-zsh-hook preexec __noveltea_preexec\nadd-zsh-hook precmd __noveltea_precmd\n`,
      { encoding: 'utf8', mode: 0o600 },
    );
    fs.writeFileSync(path.join(directory, '.zlogin'), sourceUserStartup('.zlogin'), {
      encoding: 'utf8',
      mode: 0o600,
    });
    fs.appendFileSync(path.join(directory, '.zshrc'), shellCliPath(cliDirectory), 'utf8');
    fs.appendFileSync(path.join(directory, '.zlogin'), shellCliPath(cliDirectory), 'utf8');
    return disposablePreparedShell(['-il'], { ...env, ZDOTDIR: directory }, directory);
  } catch (error) {
    fs.rmSync(directory, { recursive: true, force: true });
    throw error;
  }
}

function preparePowerShell(
  env: Record<string, string>,
  cliDirectory?: string,
): PreparedTerminalShell {
  const script = [
    ...(cliDirectory
      ? [
          `$__novelteaCliDirectory = '${cliDirectory.replaceAll("'", "''")}'`,
          '$env:Path = (@($__novelteaCliDirectory) + @($env:Path -split [IO.Path]::PathSeparator | Where-Object { $_ -and $_ -ne $__novelteaCliDirectory })) -join [IO.Path]::PathSeparator',
        ]
      : []),
    '$global:__novelteaRunning = $false',
    '$global:__novelteaLifecycleEnabled = $false',
    '$global:__novelteaEsc = [char]27',
    '$global:__novelteaBel = [char]7',
    '$global:__novelteaPreviousPrompt = $function:prompt',
    'try {',
    '  $global:__novelteaPreviousReadLine = $function:PSConsoleHostReadLine',
    '  if ($null -eq $global:__novelteaPreviousReadLine) { throw "PSConsoleHostReadLine is not active" }',
    '  function global:PSConsoleHostReadLine {',
    '    $line = & $global:__novelteaPreviousReadLine',
    '    [Console]::Write($global:__novelteaEsc + "]633;C" + $global:__novelteaBel)',
    '    $global:__novelteaRunning = $true',
    '    return $line',
    '  }',
    '  $global:__novelteaLifecycleEnabled = $true',
    '} catch {}',
    'function global:prompt {',
    '  $status = $?',
    '  if ($global:__novelteaLifecycleEnabled -and $global:__novelteaRunning) {',
    '    $code = if ($status) { 0 } else { 1 }',
    '    [Console]::Write($global:__novelteaEsc + "]633;D;$code" + $global:__novelteaBel)',
    '    $global:__novelteaRunning = $false',
    '  }',
    '  try { [Console]::Write($global:__novelteaEsc + "]7;" + ([System.Uri]::new($pwd.ProviderPath).AbsoluteUri) + $global:__novelteaBel) } catch {}',
    '  if ($global:__novelteaLifecycleEnabled) { [Console]::Write($global:__novelteaEsc + "]633;A" + $global:__novelteaBel) }',
    '  if ($null -ne $global:__novelteaPreviousPrompt) { return & $global:__novelteaPreviousPrompt }',
    '  return "PS $($executionContext.SessionState.Path.CurrentLocation)> "',
    '}',
  ].join('\n');
  return {
    args: ['-NoLogo', '-NoExit', '-Command', script],
    env,
    integrationExpected: true,
    dispose() {},
  };
}

function disposablePreparedShell(
  args: string[],
  env: Record<string, string>,
  directory: string,
): PreparedTerminalShell {
  return {
    args,
    env,
    integrationExpected: true,
    dispose() {
      fs.rmSync(directory, { recursive: true, force: true });
    },
  };
}

function shellQuote(value: string): string {
  return `'${value.replaceAll("'", `'\\''`)}'`;
}
