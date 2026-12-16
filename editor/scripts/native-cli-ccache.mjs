export function nativeCliCcacheArguments(env) {
  // Local CMake owns launcher normalization and statistics; CI owns its own cache environment.
  if (
    env.NOVELTEA_CLI_USE_CCACHE === '1' &&
    (env.CI !== undefined || env.GITHUB_ACTIONS !== undefined)
  ) {
    return ['-DCMAKE_C_COMPILER_LAUNCHER=ccache', '-DCMAKE_CXX_COMPILER_LAUNCHER=ccache'];
  }
  return [];
}
