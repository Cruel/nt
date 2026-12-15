import assert from 'node:assert/strict';
import test from 'node:test';
import { nativeCliCcacheArguments } from '../../editor/scripts/native-cli-ccache.mjs';

test('local CLI builds leave compiler launcher selection to CMake', () => {
    assert.deepEqual(nativeCliCcacheArguments({}), []);
    assert.deepEqual(nativeCliCcacheArguments({ NOVELTEA_CLI_USE_CCACHE: '1' }), []);
    assert.deepEqual(nativeCliCcacheArguments({
        NOVELTEA_CLI_USE_CCACHE: '1', CMAKE_CXX_COMPILER_LAUNCHER: 'custom-launcher',
    }), []);
});

test('CI CLI builds retain their explicit opt-in compiler launchers', () => {
    const expected = ['-DCMAKE_C_COMPILER_LAUNCHER=ccache', '-DCMAKE_CXX_COMPILER_LAUNCHER=ccache'];
    for (const marker of ['CI', 'GITHUB_ACTIONS']) {
        // Match CMake's DEFINED ENV check, including an empty marker.
        for (const value of ['true', '']) {
            assert.deepEqual(nativeCliCcacheArguments({ [marker]: value }), []);
            assert.deepEqual(nativeCliCcacheArguments({ [marker]: value, NOVELTEA_CLI_USE_CCACHE: '0' }), []);
            assert.deepEqual(nativeCliCcacheArguments({ [marker]: value, NOVELTEA_CLI_USE_CCACHE: '1' }), expected);
        }
    }
});
