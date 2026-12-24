"""Read-only launch and release receipt witnesses for finalized native exports."""

import json
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time


def smoke_receipt_path():
    value = os.environ.get('NOVELTEA_NATIVE_SMOKE_EVIDENCE_OUTPUT')
    if value:
        path = Path(value)
        path.unlink(missing_ok=True)
        return path
    return None


def write_smoke_receipt(path, target, checks, detail, test):
    if path is None:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({
        'format': 'noveltea-platform-native-smoke',
        'formatVersion': 1,
        'target': target,
        'status': 'passed',
        'checks': checks,
        'detail': detail,
        'test': test,
    }, indent=2) + '\n', encoding='utf-8')


def signal_group(pgid, sig):
    """Signal a process group and report whether it still exists."""
    try:
        os.killpg(pgid, sig)
    except ProcessLookupError:
        return False
    except PermissionError:
        # macOS answers EPERM while only exited, unreaped members remain.
        pass
    return True


def stop_player_group(process):
    """Kill the whole portable/AppImage process group, even if its leader exited."""
    if os.name == 'nt':
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
        return
    for sig in (signal.SIGTERM, signal.SIGKILL):
        if not signal_group(process.pid, sig):
            break
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            process.poll()
            if not signal_group(process.pid, 0):
                return
            time.sleep(.05)
    process.wait(timeout=5)
    if signal_group(process.pid, 0):
        raise AssertionError('Player process group survived cleanup')


def wait_for_player_loop(process, log_path, timeout=45):
    """Require actual gameplay initialization, not merely a live process."""
    required = (b'[engine] entering main loop',
                b'[engine] loaded compiled project: project:/game.ntpkg')
    rejected = (b'NOVELTEA_PLAYER_STARTUP_FAILED', b'Engine initialization failed',
                b'asset not found while reading system:/')
    deadline = time.monotonic() + timeout
    log = b''
    while time.monotonic() < deadline:
        log = log_path.read_bytes()
        if process.poll() is not None or any(message in log for message in rejected):
            break
        if all(message in log for message in required):
            # Catch immediate failure after the loop announcement.
            time.sleep(.25)
            log = log_path.read_bytes()
            if process.poll() is None and not any(message in log for message in rejected):
                return
            break
        time.sleep(.1)
    raise AssertionError(('Player did not initialize a live gameplay loop',
                          process.poll(), log[-8000:].decode('utf-8', errors='replace')))


def launch_player(executable, cwd, environment):
    # File-backed logging avoids a full stderr pipe blocking renderer startup.
    with tempfile.TemporaryDirectory(prefix='nt-player-launch-') as temporary:
        log_path = Path(temporary) / 'player.log'
        with log_path.open('wb') as log:
            process = subprocess.Popen([str(executable)], cwd=cwd, env=environment,
                                       stdout=log, stderr=subprocess.STDOUT,
                                       start_new_session=os.name != 'nt')
            try:
                wait_for_player_loop(process, log_path)
            finally:
                stop_player_group(process)
    return process.returncode
