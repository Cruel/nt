#ifndef NOVELTEA_TEST_BUILD_PATHS_HPP
#define NOVELTEA_TEST_BUILD_PATHS_HPP

namespace noveltea::test_paths {

const char* source_dir() noexcept;
const char* runtime_asset_root() noexcept;
const char* doc_examples() noexcept;
const char* vrm_fixture_dir() noexcept;
const char* engine_worker() noexcept;

} // namespace noveltea::test_paths

#ifndef NOVELTEA_SOURCE_DIR
#define NOVELTEA_SOURCE_DIR (::noveltea::test_paths::source_dir())
#endif
#ifndef NOVELTEA_TEST_RUNTIME_ASSET_ROOT
#define NOVELTEA_TEST_RUNTIME_ASSET_ROOT (::noveltea::test_paths::runtime_asset_root())
#endif
#if defined(NOVELTEA_HAS_DOC_EXAMPLES) && !defined(NOVELTEA_DOC_EXAMPLES)
#define NOVELTEA_DOC_EXAMPLES (::noveltea::test_paths::doc_examples())
#endif
#ifndef NOVELTEA_VRM_FIXTURE_DIR
#define NOVELTEA_VRM_FIXTURE_DIR (::noveltea::test_paths::vrm_fixture_dir())
#endif
#ifndef NOVELTEA_TEST_ENGINE_WORKER
#define NOVELTEA_TEST_ENGINE_WORKER (::noveltea::test_paths::engine_worker())
#endif

#endif // NOVELTEA_TEST_BUILD_PATHS_HPP
