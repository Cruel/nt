#include "tooling_native.hpp"
#include "../../tools/project_authoring/validation_work_instrumentation.hpp"

#include <catch2/catch_test_macros.hpp>
#include <noveltea/core/json_access.hpp>

#include <filesystem>
#include <chrono>
#include <fstream>
#include <string>

namespace {

jsoncons::json coverage_request()
{
    return jsoncons::json::object(
        {{"projectRoot", NOVELTEA_SOURCE_DIR},
         {"systemRoot", std::string(NOVELTEA_SOURCE_DIR) + "/engine/assets/system"},
         {"locales", jsoncons::json::array({jsoncons::json::object(
                         {{"locale", "en"},
                          {"supported", true},
                          {"fonts", jsoncons::json::array()},
                          {"messages", jsoncons::json::array({jsoncons::json::object(
                                           {{"messageId", "probe"},
                                            {"sourcePath", "/probe"},
                                            {"text", "Readable text"}})})}})})}});
}

TEST_CASE("font coverage tooling loads system assets from an explicit root")
{
    const auto result = noveltea::tooling::validate_font_coverage(
        noveltea::core::json_access::dump(coverage_request()));
    const auto response = noveltea::core::json_access::parse(result.response_json).value();
    INFO(result.response_json);
    CHECK(response.at("ok") == true);
    CHECK(response.at("success") == true);
}

TEST_CASE("font coverage diagnoses an explicit unavailable system root without falling back")
{
    auto request = coverage_request();
    const auto root = std::filesystem::path(NOVELTEA_SOURCE_DIR) / "tests/missing-font-system-root";
    REQUIRE_FALSE(std::filesystem::exists(root));
    request["systemRoot"] = root.string();
    const auto result =
        noveltea::tooling::validate_font_coverage(noveltea::core::json_access::dump(request));
    const auto response = noveltea::core::json_access::parse(result.response_json).value();
    CHECK(response.at("ok") == false);
    const auto message = response.at("error").as<std::string>();
    CHECK(message.find("system:/fonts/LiberationSans.ttf") != std::string::npos);
    CHECK(message.find(root.string()) != std::string::npos);
}

TEST_CASE("font coverage sharing preserves per-message and per-locale results")
{
    auto combined = coverage_request();
    auto first = jsoncons::json(combined["locales"][0]);
    first["messages"] = jsoncons::json::array({jsoncons::json::object(
        {{"messageId", "first"}, {"sourcePath", "/first"}, {"text", "Repeated test \u0378"}})});
    auto second = first;
    second["locale"] = "fr";
    second["messages"] = jsoncons::json::array({jsoncons::json::object(
        {{"messageId", "second"}, {"sourcePath", "/second"}, {"text", "Repeated test \u0378"}})});
    combined["locales"] = jsoncons::json::array({first, second});
    auto only_first = combined;
    only_first["locales"] = jsoncons::json::array({first});
    auto only_second = combined;
    only_second["locales"] = jsoncons::json::array({second});

    const auto all =
        noveltea::core::json_access::parse(
            noveltea::tooling::validate_font_coverage(noveltea::core::json_access::dump(combined))
                .response_json)
            .value();
    const auto a =
        noveltea::core::json_access::parse(
            noveltea::tooling::validate_font_coverage(noveltea::core::json_access::dump(only_first))
                .response_json)
            .value();
    const auto b =
        noveltea::core::json_access::parse(noveltea::tooling::validate_font_coverage(
                                               noveltea::core::json_access::dump(only_second))
                                               .response_json)
            .value();
    REQUIRE(all.at("ok") == true);
    REQUIRE(a.at("ok") == true);
    REQUIRE(b.at("ok") == true);
    auto expected = a.at("diagnostics");
    for (const auto& diagnostic : (b.at("diagnostics")).array_range())
        expected.push_back(diagnostic);
    CHECK(all.at("diagnostics") == expected);
}

TEST_CASE("font coverage groups identical cluster findings without losing occurrences")
{
    auto request = coverage_request();
    auto& messages = request["locales"][0]["messages"];
    messages[0]["text"] = "珍珍珍";
    messages.push_back(messages[0]);
    messages[1]["text"] = "珍珍";
    messages.push_back(messages[0]);
    messages[2]["sourcePath"] = "/other";
    messages[2]["text"] = "珍";
    messages.push_back(messages[0]);
    messages[3]["textStyle"] = "caption";
    const auto result =
        noveltea::core::json_access::parse(
            noveltea::tooling::validate_font_coverage(noveltea::core::json_access::dump(request))
                .response_json)
            .value();
    REQUIRE(result.at("ok") == true);
    const auto& findings = result.at("diagnostics");
    REQUIRE(findings.size() == 3);
    CHECK(findings[0]["occurrenceCount"] == 5);
    CHECK(findings[0]["message"].as<std::string>().find("(5 occurrences)") != std::string::npos);
    CHECK(findings[1]["path"] == "/other");
    CHECK(findings[1]["occurrenceCount"] == 1);
    CHECK(findings[2]["textStyle"] == "caption");
    CHECK(findings[2]["occurrenceCount"] == 3);
    const auto retained =
        noveltea::core::json_access::parse(
            noveltea::tooling::validate_font_coverage(noveltea::core::json_access::dump(request))
                .response_json)
            .value();
    CHECK(retained.at("diagnostics") == findings);
}

TEST_CASE("font coverage retains exact per-locale text, including deterministic missing glyphs")
{
    auto request = coverage_request();
    request["locales"][0]["messages"][0]["text"] = "Missing ͸";
    auto french = jsoncons::json(request["locales"][0]);
    french["locale"] = "fr";
    french["messages"][0]["text"] = "Missing ͸";
    request["locales"].push_back(french);
    const auto run = [&](const jsoncons::json& value) {
        return noveltea::core::json_access::parse(noveltea::tooling::validate_font_coverage(
                                                      noveltea::core::json_access::dump(value))
                                                      .response_json)
            .value();
    };
    const auto first = run(request);
    CHECK(first["work"]["executedLocales"] == 2);
    CHECK(first["work"]["reusedLocales"] == 0);
    REQUIRE_FALSE(first.at("diagnostics").empty());
    REQUIRE(run(request)["work"]["executedLocales"] == 0);

    request["locales"][1]["messages"][0]["text"] = "Changed ΀";
    const auto changed = run(request);
    REQUIRE(changed["work"]["executedLocales"] == 1);
    REQUIRE(changed["work"]["reusedLocales"] == 1);
    auto english = request;
    english["locales"] = jsoncons::json::array({request["locales"][0]});
    auto only_french = request;
    only_french["locales"] = jsoncons::json::array({request["locales"][1]});
    const auto english_result = run(english);
    const auto french_result = run(only_french);
    auto expected = jsoncons::json(english_result["diagnostics"]);
    for (const auto& issue : (french_result["diagnostics"]).array_range())
        expected.push_back(issue);
    REQUIRE(changed["diagnostics"] == expected);
}

TEST_CASE("font coverage separates shared Message uses by resolved face and style")
{
    auto request = coverage_request();
    auto& messages = request["locales"][0]["messages"];
    const std::string japanese = "日本語";
    const std::string japanese_face = "project:/tests/projects/feature-lab/assets/fonts/ipag.ttf";
    const std::string latin_face =
        "project:/tests/projects/feature-lab/assets/fonts/DejaVuSans.ttf";
    messages = jsoncons::json::array(
        {jsoncons::json::object({{"messageId", "shared"},
                                 {"sourcePath", "/japanese"},
                                 {"text", japanese},
                                 {"fonts", jsoncons::json::array({japanese_face})},
                                 {"styleSignature", "japanese-regular"}}),
         jsoncons::json::object({{"messageId", "shared"},
                                 {"sourcePath", "/latin"},
                                 {"text", japanese},
                                 {"fonts", jsoncons::json::array({latin_face})},
                                 {"styleSignature", "latin-regular"}}),
         jsoncons::json::object({{"messageId", "shared"},
                                 {"sourcePath", "/bold"},
                                 {"text", japanese},
                                 {"fonts", jsoncons::json::array({japanese_face})},
                                 {"styleSignature", "latin-real-bold"}})});
    const auto run = [&] {
        return noveltea::core::json_access::parse(noveltea::tooling::validate_font_coverage(
                                                      noveltea::core::json_access::dump(request))
                                                      .response_json)
            .value();
    };
    auto result = run();
    REQUIRE(result.at("ok") == true);
    REQUIRE_FALSE(result.at("diagnostics").empty());
    for (const auto& diagnostic : (result.at("diagnostics")).array_range())
        CHECK(diagnostic.at("path") == "/latin");
    CHECK(run().at("work").at("executedLocales") == 0);
    const auto ledger = noveltea::tooling::font_coverage_ledger();
    REQUIRE(noveltea::tooling::restore_font_coverage_ledger("[]"));
    REQUIRE(noveltea::tooling::restore_font_coverage_ledger(ledger));
    // A changed face under the same Message ID must not reuse the earlier
    // successful bold result, even when text and locale remain identical.
    messages[2]["fonts"] = jsoncons::json::array({latin_face});
    result = run();
    REQUIRE(result.at("ok") == true);
    CHECK(result.at("work").at("executedLocales") == 1);
    CHECK(result.at("work").at("executedShapes") == 1);
    CHECK(result.at("work").at("reusedShapes") == 2);
    bool bold_failed = false;
    for (const auto& diagnostic : (result.at("diagnostics")).array_range())
        bold_failed |= diagnostic.at("path") == "/bold";
    CHECK(bold_failed);
}

TEST_CASE("font coverage ledger retains recently used shapes under capacity pressure")
{
    struct RestoreLedger {
        std::string prior;
        ~RestoreLedger() { (void)noveltea::tooling::restore_font_coverage_ledger(prior); }
    } restore{noveltea::tooling::font_coverage_ledger()};
    REQUIRE(noveltea::tooling::restore_font_coverage_ledger("[]"));
    auto request = coverage_request();
    const auto run = [](const jsoncons::json& value) {
        return noveltea::core::json_access::parse(noveltea::tooling::validate_font_coverage(
                                                      noveltea::core::json_access::dump(value))
                                                      .response_json)
            .value();
    };
    // A large Project can fill the persisted shape budget before the next
    // Project validates. Lexical ordering must not decide which proofs survive.
    auto bulk = coverage_request();
    auto& bulk_locale = bulk["locales"][0];
    bulk_locale["locale"] = "aa";
    bulk_locale["messages"] = jsoncons::json::array();
    for (int i = 0; i < 520; ++i) {
        const auto suffix = std::to_string(i);
        bulk_locale["messages"].push_back(
            jsoncons::json::object({{"messageId", "bulk-" + suffix},
                                    {"sourcePath", "/bulk/" + suffix},
                                    {"text", "Coverage pressure " + suffix}}));
    }
    REQUIRE(run(bulk)["work"]["executedShapes"] == 520);
    // Promote an old shape through a different Message use. The locale
    // result must miss, but the content-proven shape must hit.
    auto promoted = bulk;
    promoted["locales"][0]["messages"] = jsoncons::json::array({bulk_locale["messages"][0]});
    promoted["locales"][0]["messages"][0]["sourcePath"] = "/promoted";
    const auto promotion = run(promoted);
    REQUIRE(promotion["ok"] == true);
    CHECK(promotion["work"]["executedShapes"] == 0);
    CHECK(promotion["work"]["reusedShapes"] == 1);
    auto& messages = request["locales"][0]["messages"];
    messages[0]["text"] = "Recent coverage one";
    messages.push_back(jsoncons::json::object(
        {{"messageId", "two"}, {"sourcePath", "/two"}, {"text", "Recent coverage two"}}));
    messages.push_back(jsoncons::json::object(
        {{"messageId", "three"}, {"sourcePath", "/three"}, {"text", "Recent coverage three"}}));
    REQUIRE(run(request)["work"]["executedShapes"] == 3);
    const auto ledger = noveltea::tooling::font_coverage_ledger();
    REQUIRE(noveltea::tooling::restore_font_coverage_ledger("[]"));
    REQUIRE(noveltea::tooling::restore_font_coverage_ledger(ledger));
    CHECK(noveltea::tooling::font_coverage_ledger() == ledger);
    promoted["locales"][0]["messages"][0]["sourcePath"] = "/promoted-after-restore";
    const auto retained = run(promoted);
    REQUIRE(retained["ok"] == true);
    CHECK(retained["work"]["executedShapes"] == 0);
    CHECK(retained["work"]["reusedShapes"] == 1);
    messages[2]["text"] = "Changed coverage three";
    const auto changed = run(request);
    REQUIRE(changed["ok"] == true);
    CHECK(changed["work"]["executedShapes"] == 1);
    CHECK(changed["work"]["reusedShapes"] == 2);
}

TEST_CASE("font coverage invalidates same-size restored-mtime font changes")
{
    const auto root = std::filesystem::temp_directory_path() /
                      ("noveltea-font-cache-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }
    } cleanup{root};
    std::filesystem::create_directories(root / "fonts");
    const auto source = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                        "engine/assets/system/fonts/LiberationSans.ttf";
    const auto target = root / "fonts/LiberationSans.ttf";
    std::filesystem::copy_file(source, target);
    auto request = coverage_request();
    request["systemRoot"] = root.string();
    const auto run = [&]() {
        return noveltea::core::json_access::parse(noveltea::tooling::validate_font_coverage(
                                                      noveltea::core::json_access::dump(request))
                                                      .response_json)
            .value();
    };
    REQUIRE(run()["work"]["executedLocales"] == 1);
    noveltea::authoring::ValidationWorkCounters retained_work;
    {
        noveltea::authoring::ScopedValidationWork scope(retained_work);
        REQUIRE(run()["work"]["executedLocales"] == 0);
    }
#if defined(__linux__) && NOVELTEA_ENABLE_VALIDATION_COUNTERS
    CHECK(retained_work.get<noveltea::authoring::WorkCounter::FontProofReads>() == 0);
    CHECK(retained_work.get<noveltea::authoring::WorkCounter::FontBytesHashed>() == 0);
#endif
    std::filesystem::remove(target);
    const auto missing = run();
    REQUIRE(missing["ok"] == false);
    REQUIRE(missing["work"]["executedLocales"] == 1);
    REQUIRE(run()["work"]["executedLocales"] == 0);
    std::filesystem::copy_file(source, target);
    // Restoring byte-identical content admits the existing successful result
    // even if inode and mtime differ after recreating the file.
    REQUIRE(run()["work"]["executedLocales"] == 0);
    const auto timestamp = std::filesystem::last_write_time(target);
    {
        std::fstream file(target, std::ios::binary | std::ios::in | std::ios::out);
        REQUIRE(file.good());
        char marker = 0;
        file.read(&marker, 1);
        file.seekp(0);
        marker ^= 0x01;
        file.write(&marker, 1);
    }
    std::filesystem::last_write_time(target, timestamp);
    REQUIRE(run()["work"]["executedLocales"] == 1);
    std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing);
    REQUIRE(run()["work"]["executedLocales"] == 0);
    REQUIRE(run()["work"]["executedLocales"] == 0);
}

TEST_CASE("font coverage invalidates only locales consuming an edited Project font")
{
    const auto root = std::filesystem::temp_directory_path() /
                      ("noveltea-font-consumer-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }
    } cleanup{root};
    std::filesystem::create_directories(root / "fonts");
    const auto original = std::filesystem::path(NOVELTEA_SOURCE_DIR) /
                          "engine/assets/system/fonts/LiberationSans.ttf";
    const auto target = root / "fonts/custom.ttf";
    std::filesystem::copy_file(original, target);

    auto request = coverage_request();
    request["projectRoot"] = root.string();
    request["locales"][0]["fonts"] = jsoncons::json::array({"project:/fonts/custom.ttf"});
    auto french = jsoncons::json(request["locales"][0]);
    french["locale"] = "fr";
    french["fonts"] = jsoncons::json::array();
    request["locales"].push_back(french);
    const auto run = [&] {
        return noveltea::core::json_access::parse(noveltea::tooling::validate_font_coverage(
                                                      noveltea::core::json_access::dump(request))
                                                      .response_json)
            .value();
    };
    REQUIRE(run()["work"]["executedLocales"] == 2);
    REQUIRE(run()["work"]["executedLocales"] == 0);
    const auto timestamp = std::filesystem::last_write_time(target);
    {
        std::fstream font(target, std::ios::binary | std::ios::in | std::ios::out);
        REQUIRE(font.good());
        char changed = 0;
        font.read(&changed, 1);
        font.seekp(0);
        changed ^= 0x01;
        font.write(&changed, 1);
    }
    std::filesystem::last_write_time(target, timestamp);
    const auto after_bytes = run();
    REQUIRE(after_bytes["work"]["executedLocales"] == 1);
    REQUIRE(after_bytes["work"]["reusedLocales"] == 1);
    std::filesystem::copy_file(original, target, std::filesystem::copy_options::overwrite_existing);
    REQUIRE(run()["work"]["reusedLocales"] == 2);

    request["locales"][0]["fonts"] = jsoncons::json::array();
    const auto after_stack = run();
    REQUIRE(after_stack["work"]["executedLocales"] == 1);
    REQUIRE(after_stack["work"]["reusedLocales"] == 1);
}

TEST_CASE("font coverage uses compact digest keys, caches >16KB shapes, and rejects retired keys")
{
    struct RestoreLedger {
        std::string prior;
        ~RestoreLedger() { (void)noveltea::tooling::restore_font_coverage_ledger(prior); }
    } restore{noveltea::tooling::font_coverage_ledger()};
    REQUIRE(noveltea::tooling::restore_font_coverage_ledger("[]"));

    std::string large_paragraph;
    large_paragraph.reserve(24 * 1024);
    for (int i = 0; i < 600; ++i)
        large_paragraph += "Long paragraph prose for compact digest caching. ";
    REQUIRE(large_paragraph.size() > 16384);

    auto request = coverage_request();
    request["locales"][0]["messages"] = jsoncons::json::array(
        {jsoncons::json::object(
             {{"messageId", "large-a"}, {"sourcePath", "/large/a"}, {"text", large_paragraph}}),
         jsoncons::json::object({{"messageId", "small-b"},
                                 {"sourcePath", "/small/b"},
                                 {"text", "Initial short text"}})});
    const auto run = [&](const jsoncons::json& value) {
        return noveltea::core::json_access::parse(noveltea::tooling::validate_font_coverage(
                                                      noveltea::core::json_access::dump(value))
                                                      .response_json)
            .value();
    };

    const auto initial = run(request);
    REQUIRE(initial.at("ok") == true);
    CHECK(initial["work"]["executedLocales"] == 1);
    CHECK(initial["work"]["executedShapes"] == 2);

    // Mutate only the small message; the >16KB paragraph must hit the shape cache.
    request["locales"][0]["messages"][1]["text"] = "Edited short text";
    const auto edited = run(request);
    REQUIRE(edited.at("ok") == true);
    CHECK(edited["work"]["executedLocales"] == 1);
    CHECK(edited["work"]["executedShapes"] == 1);
    CHECK(edited["work"]["reusedShapes"] == 1);

    // Verify ledger keys are compact digests rather than embedded text/JSON dumps.
    const auto ledger_json = noveltea::tooling::font_coverage_ledger_json();
    REQUIRE(ledger_json.is_array());
    REQUIRE_FALSE(ledger_json.empty());
    for (const auto& entry : (ledger_json).array_range()) {
        REQUIRE(entry.contains("request"));
        const auto key = entry.at("request").as<std::string>();
        CHECK(key.size() < 128);
        CHECK(key.find("Long paragraph prose") == std::string::npos);
        CHECK((key.starts_with("font-coverage:xxh3-128:") ||
               key.starts_with("font-coverage-failure:xxh3-128:") ||
               key.starts_with("typography-shape:xxh3-128:")));
    }

    // Reject retired key prefixes atomically under the existing contract.
    for (const char* retired_key :
         {"font-coverage-groups-v1:{}", "typography-shape-v1:abc", "typography-shape-v2:abc"}) {
        const jsoncons::json retired = jsoncons::json::array(
            {jsoncons::json::object({{"request", retired_key},
                                     {"failure", false},
                                     {"exitCode", 0},
                                     {"response", "[]"},
                                     {"fingerprints", jsoncons::json::array()}})});
        CHECK_FALSE(noveltea::tooling::restore_font_coverage_ledger_json(retired));
    }

    // A corrupt persisted ledger must be a recoverable cache miss, even
    // when the member count matches the current wire shape.
    const auto before_corruption = noveltea::tooling::font_coverage_ledger();
    for (
        const char* corrupt :
        {"{",
         R"([{"request":"bad","fingerprints":[],"exitCode":0,"response":"[]","unknown":false}])",
         R"([{"request":"bad","fingerprints":[],"exitCode":2147483648,"response":"[]","failure":false}])",
         R"([{"request":"bad","fingerprints":[],"exitCode":0,"response":"{","failure":false}])",
         R"([{"request":"font-coverage-failure:xxh3-128:00000000000000000000000000000000","fingerprints":[],"exitCode":1,"response":"{}","failure":true}])",
         R"([{"request":"font-coverage:xxh3-128:00000000000000000000000000000000","fingerprints":[{"path":"a","revision":"b","unknown":"c"}],"exitCode":0,"response":"[]","failure":false}])"}) {
        CAPTURE(corrupt);
        CHECK_FALSE(noveltea::tooling::restore_font_coverage_ledger(corrupt));
        CHECK(noveltea::tooling::font_coverage_ledger() == before_corruption);
    }
}

} // namespace
