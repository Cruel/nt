"""Fail-closed launch witness regressions, independent of graphics availability."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from release_player_smoke import smoke_receipt_path, stop_player_group, wait_for_player_loop, write_smoke_receipt


class LaunchWitnessTest(unittest.TestCase):
    def witness(self, code, timeout=2):
        with tempfile.TemporaryDirectory() as temporary:
            log_path = Path(temporary) / 'player.log'
            with log_path.open('wb') as log:
                process = subprocess.Popen([sys.executable, '-u', '-c', code],
                                           stdout=log, stderr=subprocess.STDOUT,
                                           start_new_session=os.name != 'nt')
                try:
                    wait_for_player_loop(process, log_path, timeout=timeout)
                finally:
                    stop_player_group(process)

    def test_initialized_live_player(self):
        self.witness("import time; print('[engine] loaded compiled project: project:/game.ntpkg'); "
                     "print('[engine] entering main loop'); time.sleep(30)")

    def test_clean_exit_is_not_a_launch(self):
        with self.assertRaises(AssertionError):
            self.witness('pass')

    def test_alive_but_uninitialized_is_not_a_launch(self):
        with self.assertRaises(AssertionError):
            self.witness('import time; time.sleep(30)', timeout=.3)

    def test_startup_failure_overrides_loop_markers(self):
        with self.assertRaises(AssertionError):
            self.witness("import time; print('[engine] loaded compiled project: project:/game.ntpkg'); "
                         "print('[engine] entering main loop'); print('NOVELTEA_PLAYER_STARTUP_FAILED'); "
                         "time.sleep(30)")

    def test_old_receipt_is_removed_before_launch(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / 'receipt.json'
            path.write_text('stale success')
            with patch.dict(os.environ, {'NOVELTEA_NATIVE_SMOKE_EVIDENCE_OUTPUT': str(path)}):
                self.assertEqual(smoke_receipt_path(), path)
                self.assertFalse(path.exists())
                write_smoke_receipt(path, 'linux', ['linux-x11-launch'], 'fixture', 'test')
            receipt = json.loads(path.read_text())
            self.assertEqual(receipt['format'], 'noveltea-platform-native-smoke')
            self.assertEqual(receipt['formatVersion'], 1)
            self.assertEqual(receipt['checks'], ['linux-x11-launch'])


if __name__ == '__main__':
    unittest.main()
