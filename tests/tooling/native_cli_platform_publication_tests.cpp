#include "native_cli_platform_stage.hpp"
#include "native_cli_web_shell.hpp"

#include <noveltea/core/json_access.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <tuple>

namespace {
namespace fs = std::filesystem;
namespace ja = noveltea::core::json_access;

void require(bool condition, const std::string& message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void write(const fs::path& path, const std::string& bytes)
{
    std::ofstream output(path, std::ios::binary);
    if (!(output << bytes))
        throw std::runtime_error("Unable to create publication fixture.");
}

std::string read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void journal(const fs::path& output, bool accepted, bool prior_directory, bool prior_archive)
{
    write(output.string() + ".noveltea-publication-transaction.json",
          std::string{"{\"format\":\"noveltea.native-platform-publication\","} +
              "\"nonce\":\"123-456\",\"accepted\":" + (accepted ? "true" : "false") +
              ",\"rollingBack\":false,\"outputs\":[{\"kind\":\"directory\",\"removeOnly\":false,"
              "\"hadPrevious\":" +
              (prior_directory ? "true" : "false") +
              "},{\"kind\":\"archive\",\"removeOnly\":false,\"hadPrevious\":" +
              (prior_archive ? "true" : "false") + "}]}");
}

void retirement_journal(const fs::path& output, bool accepted = false, bool rolling_back = false,
                        bool had_symbols = true)
{
    write(
        output.string() + ".noveltea-publication-transaction.json",
        std::string{"{\"format\":\"noveltea.native-platform-publication\",\"nonce\":\"123-456\","} +
            "\"accepted\":" + (accepted ? "true" : "false") +
            ",\"rollingBack\":" + (rolling_back ? "true" : "false") +
            ",\"outputs\":["
            "{\"kind\":\"directory\",\"hadPrevious\":true,\"removeOnly\":false},"
            "{\"kind\":\"archive\",\"hadPrevious\":true,\"removeOnly\":false},"
            "{\"kind\":\"symbols\",\"hadPrevious\":" +
            (had_symbols ? "true" : "false") + ",\"removeOnly\":true}]}");
}

void expect_conflict(const fs::path& output)
{
    std::string error;
    noveltea::cli::PlatformPublicationLock lock(output);
    require(!noveltea::cli::recover_native_platform_publication(output, lock, error),
            "Ambiguous/incomplete publication must not recover as complete.");
    require(!error.empty(), "Recovery conflict must provide an explanation.");
    require(fs::exists(output.string() + ".noveltea-publication-transaction.json"),
            "Recovery conflict must retain its journal.");
}
} // namespace

int main()
{
    try {
        const auto temp =
            fs::temp_directory_path() /
            ("nt-platform-publication-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directory(temp);
        struct Cleanup {
            fs::path root;
            ~Cleanup()
            {
                std::error_code ignored;
                fs::remove_all(root, ignored);
            }
        } cleanup{temp};

        // A lost prior backup and vanished stage make the final artifact's
        // provenance unknowable. It might be the newly activated artifact.
        const auto uncertain = temp / "uncertain";
        fs::create_directory(uncertain);
        write(uncertain / "marker", "new-build");
        write(uncertain.string() + ".zip", "original-archive");
        write(uncertain.string() + ".zip.stage-123-456", "new-archive");
        journal(uncertain, false, true, true);
        expect_conflict(uncertain);
        require(read(uncertain / "marker") == "new-build", "Recovery must preserve ambiguity.");
        require(read(uncertain.string() + ".zip.stage-123-456") == "new-archive",
                "Recovery must preserve evidence on conflict.");

        // Transaction validation must not restore the first incumbent before
        // discovering that another member has lost its own backup.
        const auto mixed = temp / "mixed";
        fs::create_directory(mixed);
        write(mixed / "marker", "new-directory");
        fs::create_directory(mixed.string() + ".previous-123-456");
        write(mixed.string() + ".previous-123-456/marker", "old-directory");
        write(mixed.string() + ".zip", "unknown-archive");
        journal(mixed, false, true, true);
        expect_conflict(mixed);
        require(read(mixed / "marker") == "new-directory",
                "Recovery must not partially mutate the distribution on conflict.");
        require(read(mixed.string() + ".previous-123-456/marker") == "old-directory",
                "Recovery must preserve all incumbent backups on conflict.");

        // Accepted journals must not silently certify missing distribution members.
        const auto missing = temp / "accepted-missing";
        fs::create_directory(missing);
        journal(missing, true, false, false);
        expect_conflict(missing);

        // A valid interrupted multi-output replacement restores both incumbents.
        const auto rollback = temp / "rollback";
        fs::create_directory(rollback);
        write(rollback / "marker", "new-directory");
        fs::create_directory(rollback.string() + ".previous-123-456");
        write(rollback.string() + ".previous-123-456/marker", "old-directory");
        write(rollback.string() + ".zip", "new-archive");
        write(rollback.string() + ".zip.previous-123-456", "old-archive");
        journal(rollback, false, true, true);
        std::string error;
        {
            noveltea::cli::PlatformPublicationLock lock(rollback);
            require(noveltea::cli::recover_native_platform_publication(rollback, lock, error),
                    error);
        }
        require(read(rollback / "marker") == "old-directory", "Directory rollback failed.");
        require(read(rollback.string() + ".zip") == "old-archive", "Archive rollback failed.");
        require(!fs::exists(rollback.string() + ".noveltea-publication-transaction.json"),
                "Recovered journal must be removed.");

        // Recovery can be terminated after restoring the archive but before
        // restoring the directory. A durable rollback intent makes the next
        // invocation complete the interrupted pass instead of failing.
        const auto resumed = temp / "resumed";
        fs::create_directory(resumed);
        write(resumed / "marker", "new-directory");
        fs::create_directory(resumed.string() + ".previous-123-456");
        write(resumed.string() + ".previous-123-456/marker", "old-directory");
        write(resumed.string() + ".zip", "old-archive");
        journal(resumed, false, true, true);
        {
            auto file = resumed.string() + ".noveltea-publication-transaction.json";
            auto contents = read(file);
            const auto marker = contents.find("\"rollingBack\":false");
            require(marker != std::string::npos, "Fixture rollback marker absent.");
            contents.replace(marker, std::string{"\"rollingBack\":false"}.size(),
                             "\"rollingBack\":true");
            write(file, contents);
        }
        write(resumed.string() + ".noveltea-publication-transaction.json.new-123-456",
              "incomplete journal rewrite");
        {
            noveltea::cli::PlatformPublicationLock lock(resumed);
            require(noveltea::cli::recover_native_platform_publication(resumed, lock, error),
                    error);
        }
        require(read(resumed / "marker") == "old-directory",
                "Interrupted rollback did not resume.");
        require(read(resumed.string() + ".zip") == "old-archive", "Restored archive was changed.");
        require(
            !fs::exists(resumed.string() + ".noveltea-publication-transaction.json.new-123-456"),
            "Interrupted journal update debris must be cleared when rollback resumes.");

        // Linux uses a distinct, multi-artifact journal shape. Recover an
        // interrupted AppImage replacement and removal-only debug-symbol
        // retirement without losing either previously accepted output.
        const auto linux = temp / "linux";
        fs::create_directory(linux);
        write(linux / "marker", "new");
        fs::create_directory(linux.string() + ".previous-123-456");
        write(linux.string() + ".previous-123-456/marker", "old");
        write(linux.string() + ".tar.gz", "new-tar");
        write(linux.string() + ".tar.gz.previous-123-456", "old-tar");
        write(linux.string() + ".AppImage", "new-image");
        write(linux.string() + ".AppImage.previous-123-456", "old-image");
        write(linux.string() + "-symbols.tar.gz.previous-123-456", "old-symbols");
        write(linux.string() + ".noveltea-publication-transaction.json",
              R"({"format":"noveltea.native-platform-publication","nonce":"123-456",)"
              R"("accepted":false,"rollingBack":false,"outputs":[)"
              R"({"kind":"directory","hadPrevious":true,"removeOnly":false},)"
              R"({"kind":"archive-tar","hadPrevious":true,"removeOnly":false},)"
              R"({"kind":"symbols-tar","hadPrevious":true,"removeOnly":true},)"
              R"({"kind":"appimage","hadPrevious":true,"removeOnly":false}]})");
        {
            noveltea::cli::PlatformPublicationLock lock(linux);
            require(noveltea::cli::recover_native_platform_publication(linux, lock, error), error);
        }
        require(read(linux / "marker") == "old", "Linux directory was not recovered.");
        require(read(linux.string() + ".tar.gz") == "old-tar", "Linux archive not recovered.");
        require(read(linux.string() + ".AppImage") == "old-image", "AppImage not recovered.");
        require(read(linux.string() + "-symbols.tar.gz") == "old-symbols",
                "Retired Linux symbols were not recovered.");
        require(!fs::exists(linux.string() + ".noveltea-publication-transaction.json"),
                "Linux transaction journal was not removed.");

        // A macOS app is a directory but its sidecars are named from the
        // stem without .app. An interruption must restore *all* incumbents,
        // including the optional signing and symbols retirements.
        const auto mac = temp / "Tea.app";
        fs::create_directory(mac);
        write(mac / "marker", "new");
        fs::create_directory(mac.string() + ".previous-123-456");
        write(mac.string() + ".previous-123-456/marker", "old");
        const auto mac_stem = (temp / "Tea").string();
        write(mac_stem + ".zip", "new-zip");
        write(mac_stem + ".zip.previous-123-456", "old-zip");
        write(mac_stem + "-export-manifest.json", "new-manifest");
        write(mac_stem + "-export-manifest.json.previous-123-456", "old-manifest");
        write(mac_stem + "-symbols.zip", "old-symbols");
        write(mac_stem + "-signing-report.json.previous-123-456", "old-signing");
        write(mac.string() + ".noveltea-publication-transaction.json",
              R"({"format":"noveltea.native-platform-publication","nonce":"123-456",)"
              R"("accepted":false,"rollingBack":false,"outputs":[)"
              R"({"kind":"directory","hadPrevious":true,"removeOnly":false},)"
              R"({"kind":"mac-archive","hadPrevious":true,"removeOnly":false},)"
              R"({"kind":"mac-symbols","hadPrevious":true,"removeOnly":true},)"
              R"({"kind":"mac-dmg","hadPrevious":false,"removeOnly":true},)"
              R"({"kind":"mac-signing-report","hadPrevious":true,"removeOnly":true},)"
              R"({"kind":"mac-manifest","hadPrevious":true,"removeOnly":false}]})");
        {
            noveltea::cli::PlatformPublicationLock lock(mac);
            require(noveltea::cli::recover_native_platform_publication(mac, lock, error), error);
        }
        require(read(mac / "marker") == "old", "macOS bundle rollback failed.");
        require(read(mac_stem + ".zip") == "old-zip", "macOS ZIP rollback failed.");
        require(read(mac_stem + "-symbols.zip") == "old-symbols",
                "macOS symbols retirement rollback failed.");
        require(read(mac_stem + "-signing-report.json") == "old-signing",
                "macOS signing report rollback failed.");
        require(read(mac_stem + "-export-manifest.json") == "old-manifest",
                "macOS manifest rollback failed.");

        // Android publishes a single directory containing APK/AAB/report.
        // Its one-member journal must still recover a partially activated
        // replacement without assuming that a desktop ZIP sidecar exists.
        const auto android = temp / "android-distribution";
        fs::create_directory(android);
        write(android / "game.apk", "new-apk");
        const auto previous_android = fs::path(android.string() + ".previous-123-456");
        fs::create_directory(previous_android);
        write(previous_android / "game.apk", "old-apk");
        write(android.string() + ".noveltea-publication-transaction.json",
              R"({"format":"noveltea.native-platform-publication","nonce":"123-456",)"
              R"("accepted":false,"rollingBack":false,"outputs":[)"
              R"({"kind":"android-directory","hadPrevious":true,"removeOnly":false}]})");
        {
            noveltea::cli::PlatformPublicationLock lock(android);
            require(noveltea::cli::recover_native_platform_publication(android, lock, error),
                    "Android interrupted publication recovery failed: " + error);
        }
        require(read(android / "game.apk") == "old-apk",
                "Android interrupted publication failed to restore prior APK.");
        require(!fs::exists(previous_android) &&
                    !fs::exists(android.string() + ".noveltea-publication-transaction.json"),
                "Android interrupted publication retained transaction debris.");

        // The recovery API itself must never traverse a linked parent.
        const auto linked = temp / "linked";
        fs::create_directory(temp / "real");
        fs::create_directory(temp / "real/dist");
        write(temp / "real/dist.zip", "old");
        journal(temp / "real/dist", false, true, true);
        fs::create_directory(temp / "real/dist.previous-123-456");
        std::error_code symlink_error;
        fs::create_directory_symlink(temp / "real", linked, symlink_error);
        if (!symlink_error) {
            const auto issue = noveltea::cli::validate_platform_publication_path(linked / "dist");
            require(issue && issue->find("Unsafe platform output parent") != std::string::npos,
                    "Preflight must report linked output parents without throwing.");
            require(!noveltea::cli::validate_platform_publication_path(temp / "safe-output"),
                    "Preflight must accept an ordinary output parent.");
            try {
                noveltea::cli::PlatformPublicationLock lock(linked / "dist");
                require(false, "Linked-parent recovery unexpectedly acquired a lock.");
            } catch (const std::runtime_error&) {
                require(fs::exists(temp / "real/dist.noveltea-publication-transaction.json"),
                        "Linked-parent recovery mutated the journal.");
            }
        }

        // A second invocation cannot recover a journal while its publisher
        // still holds the destination lease, even in the same process.
        const auto busy = temp / "busy";
        {
            noveltea::cli::PlatformPublicationLock publisher(busy);
            bool rejected = false;
            try {
                noveltea::cli::PlatformPublicationLock second(busy);
            } catch (const std::runtime_error&) {
                rejected = true;
            }
            require(rejected, "Live publisher's destination lock must be exclusive.");
        }

        // Removing an obsolete symbols archive is an accepted, recoverable
        // operation, not an unrelated deletion after publishing the new ZIP.
        const auto retired = temp / "retired";
        fs::create_directory(retired);
        write(retired.string() + ".zip", "new-archive");
        write(retired.string() + "-symbols.zip.previous-123-456", "old-symbols");
        write(retired.string() + ".noveltea-publication-transaction.json",
              "{\"format\":\"noveltea.native-platform-publication\",\"nonce\":\"123-456\","
              "\"accepted\":true,\"rollingBack\":false,\"outputs\":["
              "{\"kind\":\"directory\",\"hadPrevious\":false,\"removeOnly\":false},"
              "{\"kind\":\"archive\",\"hadPrevious\":false,\"removeOnly\":false},"
              "{\"kind\":\"symbols\",\"hadPrevious\":true,\"removeOnly\":true}]}");
        {
            noveltea::cli::PlatformPublicationLock lock(retired);
            require(noveltea::cli::recover_native_platform_publication(retired, lock, error),
                    error);
        }
        require(!fs::exists(retired.string() + "-symbols.zip.previous-123-456"),
                "Accepted symbols retirement must clear the obsolete backup.");

        // The remove-only symbols member NEVER has a stage. A crash between
        // replacing the directory/ZIP and backing up the obsolete symbols
        // leaves the incumbent in its final location; recover the entire set.
        // Also cover interruption after backing up the symbols, and after a
        // restarted rollback restored the symbols but not the other members.
        for (const auto& [suffix, backup_taken, rolling_back] :
             {std::tuple{std::string{"before-symbols-backup"}, false, false},
              std::tuple{std::string{"after-symbols-backup"}, true, false},
              std::tuple{std::string{"resumed-symbols-rollback"}, false, true}}) {
            const auto output = temp / suffix;
            fs::create_directory(output);
            write(output / "marker", "new-directory");
            fs::create_directory(output.string() + ".previous-123-456");
            write(output.string() + ".previous-123-456/marker", "old-directory");
            write(output.string() + ".zip", "new-archive");
            write(output.string() + ".zip.previous-123-456", "old-archive");
            const auto symbols_path = output.string() + "-symbols.zip";
            write(symbols_path + (backup_taken ? ".previous-123-456" : ""), "old-symbols");
            retirement_journal(output, false, rolling_back);
            {
                noveltea::cli::PlatformPublicationLock lock(output);
                error.clear();
                require(noveltea::cli::recover_native_platform_publication(output, lock, error),
                        suffix + ": " + error);
            }
            require(read(output / "marker") == "old-directory",
                    suffix + ": previous directory not restored");
            require(read(output.string() + ".zip") == "old-archive",
                    suffix + ": previous archive not restored");
            require(read(symbols_path) == "old-symbols",
                    suffix + ": previous symbols not restored");
            require(!fs::exists(output.string() + ".noveltea-publication-transaction.json"),
                    suffix + ": rollback journal still exists");
            require(!fs::exists(symbols_path + ".previous-123-456"),
                    suffix + ": symbols backup not consumed");
        }

        // With no prior symbols archive, the journal cannot own a new file
        // that appeared at the retirement path. Recovery must not delete it.
        const auto foreign = temp / "foreign-symbols";
        fs::create_directory(foreign);
        write(foreign.string() + ".zip", "new-archive");
        write(foreign.string() + "-symbols.zip", "other-publisher");
        retirement_journal(foreign, false, false, false);
        expect_conflict(foreign);
        require(read(foreign.string() + "-symbols.zip") == "other-publisher",
                "Recovery must not remove symbols never owned by this transaction.");

        noveltea::cli::PlatformExportTools tools;
        tools.cancelled = [] { return true; };
        tools.prepare_package = [](const auto&, const auto&, const auto&) {
            return noveltea::cli::PlatformJson::object();
        };
        tools.create_archive = [](const auto&) { return noveltea::cli::PlatformJson::object(); };
        tools.resize_image = [](const auto&) { return noveltea::cli::PlatformJson::object(); };
        tools.physical_sources_current = [](const auto&) { return true; };
        noveltea::cli::PlatformPublicationLock cancel_lock(temp / "not-published");
        using Json = noveltea::cli::PlatformJson;
        const auto empty = Json::object();
        const auto windows_profile = Json::object({{"target", "windows"}});
        const auto web_profile = Json::object({{"target", "web"}});
        const noveltea::cli::PlatformResolvedExportSettings unsigned_settings{
            Json::object({{"javaHome", "/unused/jdk"}}), empty, false};
        const auto cancelled = noveltea::cli::stage_native_platform_export(
            empty, windows_profile, empty, temp, temp / "icon.png", temp / "not-published", false,
            false, false, false, unsigned_settings, cancel_lock, tools, [] { return true; });
        require(ja::value_or(cancelled.envelope, "exitCode", 0) == 130 &&
                    ja::value_or(cancelled.envelope, "cancelled", false) &&
                    cancelled.envelope.at("diagnostics").at(0).at("code") == "export-cancelled",
                "Native platform cancellation must preserve CLI exit and JSON contracts.");
        require(!fs::exists(temp / "not-published"),
                "Cancelled export must not publish a distribution.");
        const auto cancelled_web = noveltea::cli::stage_native_platform_export(
            empty, web_profile, empty, temp, temp / "icon.png", temp / "not-published", false,
            false, false, false, unsigned_settings, cancel_lock, tools, [] { return true; });
        require(ja::value_or(cancelled_web.envelope, "exitCode", 0) == 130 &&
                    ja::value_or(cancelled_web.envelope, "cancelled", false) &&
                    cancelled_web.envelope.at("diagnostics").at(0).at("code") == "export-cancelled",
                "Native Web cancellation must fail before publication with exit 130.");
        require(!fs::exists(temp / "not-published") && !fs::exists(temp / "not-published.zip"),
                "Cancelled Web export must not leave published outputs.");
        const auto encoded = noveltea::cli::web_shell_json("</script>\"\\\n");
        require(encoded.find("</script>") == std::string::npos &&
                    encoded.find("\\u003c/script>") != std::string::npos &&
                    encoded.find("\\\"") != std::string::npos,
                "Web shell script strings must not permit markup breakout.");
        const auto shell = noveltea::cli::web_player_shell(
            "__SW__ <script>", "en", "#123456", "#000000", "/nested/game/", "icon.ico",
            "player.a.js", "player.b.wasm", "player.c.data", true);
        require(shell.find("<h1>__SW__ &lt;script&gt;</h1>") != std::string::npos &&
                    shell.find("/nested/game/player.b.wasm") != std::string::npos &&
                    shell.find("/nested/game/service-worker.js") != std::string::npos,
                "Web shell must escape authored names without recursively substituting tokens.");
        // Signed requests must reach the common stage with their resolved
        // credentials and still fail closed before preparing or publishing.
        const noveltea::cli::PlatformResolvedExportSettings signed_settings{
            Json::object({{"javaHome", "/unused/jdk"}}),
            Json::object({{"windows", Json::object({{"command", "signtool"},
                                                    {"args", Json::array({"{subject}"})},
                                                    {"verifyCommand", "signtool"},
                                                    {"verifyArgs", Json::array({"{subject}"})}})}}),
            true};
        const auto not_signed = noveltea::cli::stage_native_platform_export(
            empty, windows_profile, empty, temp, temp / "icon.png", temp / "not-published", false,
            false, false, false, signed_settings, cancel_lock, tools, [] { return true; });
        require(ja::value_or(not_signed.envelope, "exitCode", 0) == 130 &&
                    not_signed.envelope.at("diagnostics").at(0).at("code") == "export-cancelled",
                "Resolved signing must preserve cancellation when passed to the common stage.");
        require(!fs::exists(temp / "not-published"),
                "Unsupported signed export must not publish any output.");
        const auto no_signer = noveltea::cli::stage_native_platform_export(
            empty, windows_profile, empty, temp, temp / "icon.png", temp / "not-published", false,
            false, false, false,
            noveltea::cli::PlatformResolvedExportSettings{
                noveltea::cli::PlatformJson::object(), noveltea::cli::PlatformJson::object(), true},
            cancel_lock, tools, [] { return true; });
        require(no_signer.envelope.at("diagnostics").at(0).at("code") ==
                    "platform.signing_profile_required",
                "Common stage must reject an unbound signed request.");
        std::cout << "Native platform publication recovery passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
