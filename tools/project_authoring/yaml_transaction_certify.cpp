#include "yaml_transaction.hpp"

#include "source_authority.hpp"
#include "validation_work_instrumentation.hpp"
#include <noveltea/core/fingerprint.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace noveltea::authoring;

void require(bool okay, std::string_view why)
{
    if (!okay)
        throw std::runtime_error(std::string(why));
}

void write(const fs::path& path, std::string_view contents)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    require(static_cast<bool>(out), "Cannot prepare physical transaction fixture");
}

std::string read(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    require(static_cast<bool>(in), "Cannot read physical transaction fixture");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct TemporaryProject {
    fs::path root;
    TemporaryProject()
    {
        root = fs::temp_directory_path() /
               ("noveltea-native-yaml-transaction-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root / "records/rooms");
    }
    ~TemporaryProject()
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

YamlTransactionTarget change(std::string path, std::string baseline, std::string pointer,
                             std::string replacement)
{
    YamlTransactionTarget target;
    target.path = std::move(path);
    target.expected_revision = exact_source_revision(baseline);
    target.baseline_source = std::move(baseline);
    target.edits = {{std::move(pointer), std::move(replacement)}};
    return target;
}

// Run a genuinely independent process while the parent is holding the lock.
// The probe must not rely on a race with the OS scheduler to observe contention.
bool probe_competing_writer(const fs::path& executable, const fs::path& root)
{
#ifdef _WIN32
    const auto program = fs::absolute(executable).wstring();
    const auto project = root.wstring();
    const wchar_t* argv[] = {program.c_str(), L"--probe-locked-project", project.c_str(), nullptr};
    return _wspawnv(_P_WAIT, program.c_str(), argv) == 0;
#else
    const auto child = fork();
    require(child >= 0, "Cannot fork concurrent transaction probe");
    if (child == 0) {
        execl(executable.c_str(), executable.c_str(), "--probe-locked-project", root.c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    int status = 0;
    return waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

int probe_locked_project(const fs::path& root)
{
    YamlTransactionService contender(root);
    const auto recovered = contender.recover();
    if (recovered.accepted || !recovered.error.starts_with("WORKSPACE_BUSY"))
        return 2;
    YamlTransactionTarget created;
    created.path = "records/rooms/concurrent-probe.yaml";
    created.expected_revision = "absent";
    created.create_source = "id: concurrent-probe\nlabel: Contender\n";
    const auto prepared = contender.prepare({created}, TransactionDecision::KeepComments);
    if (!prepared.accepted)
        return 3;
    const auto committed = contender.commit(prepared, TransactionDecision::KeepComments);
    if (committed.accepted || !committed.error.starts_with("WORKSPACE_BUSY") ||
        fs::exists(root / created.path))
        return 4;
    return 0;
}

void certify(const fs::path& executable)
{
    require(
        source_revision_algorithm("absent") == SourceRevisionAlgorithm::Absent &&
            source_revision_algorithm(exact_source_revision("abc")) ==
                SourceRevisionAlgorithm::Xxh3_128 &&
            source_revision_algorithm(noveltea::core::xxh3_128_revision("abc")) ==
                SourceRevisionAlgorithm::Xxh3_128 &&
            source_revision_algorithm(
                "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") ==
                SourceRevisionAlgorithm::Invalid &&
            !source_revision_matches(
                "abc", "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") &&
            !source_revision_matches("abc", "absent") &&
            !source_revision_matches("abc", "xxh3-128:06B05AB6733A618578AF5F94892F3950") &&
            !source_revision_matches("abc", "sha256:" + std::string(64, '0')) &&
            source_revision_matches("abc", "xxh3-128:06b05ab6733a618578af5f94892f3950"),
        "Algorithm-tagged source identities reject malformed and mismatched preconditions");
    for (const std::string& invalid : std::array<std::string, 8>{
             "", "sha256:", "sha256:invalid", "sha256:" + std::string(63, '0'),
             "xxh3-128:" + std::string(33, '0'), "xxh3-128:" + std::string(31, '0'),
             "xxh3-128:" + std::string(31, '0') + "g", "md5:" + std::string(32, '0')})
        require(source_revision_algorithm(invalid) == SourceRevisionAlgorithm::Invalid,
                "Unknown or malformed source revision must fail closed");
    {
        TemporaryProject probe;
        YamlTransactionService transaction(probe.root);
        const auto path = probe.root / "records/rooms/probe.yaml";
        const std::string before = "id: probe\nlabel: Original # keep comment\n";
        write(path, before);
        ValidationWorkCounters preparation_work;
        PreparedYamlTransaction prepared;
        {
            ScopedValidationWork track(preparation_work);
            prepared = transaction.prepare(
                {change("records/rooms/probe.yaml", before, "/label", "\"Revised\"")},
                TransactionDecision::KeepComments);
        }
        require(prepared.accepted && prepared.targets.size() == 1 &&
                    preparation_work.get<WorkCounter::TransactionSourceReads>() == 1 &&
                    preparation_work.get<WorkCounter::TransactionExactChecks>() == 1,
                "Transaction Prepare must capture one byte-exact source only once");
        ValidationWorkCounters committed_work;
        YamlTransactionResult committed;
        {
            ScopedValidationWork track(committed_work);
            committed = transaction.commit(prepared, TransactionDecision::KeepComments);
        }
        require(committed.accepted &&
                    read(path).find("label: Revised # keep comment") != std::string::npos &&
                    transaction.recover().accepted,
                "Optimized scoped Save retains comments and clean journal recovery");
        require(committed_work.get<WorkCounter::TransactionSourceReads>() <= 6 &&
                    committed_work.get<WorkCounter::TransactionJournalWrites>() == 2 &&
                    committed_work.get<WorkCounter::TransactionTargetApplications>() == 1 &&
                    committed_work.get<WorkCounter::TransactionFileSyncs>() == 6 &&
                    committed_work.get<WorkCounter::TransactionDirectorySyncs>() == 8 &&
                    committed_work.get<WorkCounter::TransactionPreconditionsMicros>() > 0 &&
                    committed_work.get<WorkCounter::TransactionBlobPreparationMicros>() > 0 &&
                    committed_work.get<WorkCounter::TransactionCommittedMarkerMicros>() > 0,
                "Save must avoid redundant target reads while retaining all durable publication "
                "phases");
    }
    {
        TemporaryProject fast;
        const auto path = fast.root / "records/rooms/fast.yaml";
        const std::string original = "id: fast\nlabel: Old # retain\n";
        write(path, original);
        YamlTransactionService writer(fast.root);
        const auto prepared =
            writer.prepare({change("records/rooms/fast.yaml", original, "/label", "\"New\"")},
                           TransactionDecision::KeepComments);
        require(prepared.accepted && prepared.targets.size() == 1,
                "Existing Room qualifies for explicit atomic Save");
        ValidationWorkCounters work;
        YamlTransactionResult result;
        {
            ScopedValidationWork track(work);
            result = writer.commit_single_file(prepared, TransactionDecision::KeepComments);
        }
        require(result.accepted && read(path) == "id: fast\nlabel: New # retain\n" &&
                    work.get<WorkCounter::TransactionJournalWrites>() == 0 &&
                    work.get<WorkCounter::TransactionFileSyncs>() == 2 &&
                    work.get<WorkCounter::TransactionDirectorySyncs>() <= 5 &&
                    writer.recover().accepted,
                "Explicit single-file Save replaces durable YAML without a journal");
        const auto rejected =
            writer.commit_single_file(prepared, TransactionDecision::KeepComments);
        require(!rejected.accepted && rejected.error.starts_with("WORKSPACE_REVISION_CONFLICT") &&
                    read(path) == "id: fast\nlabel: New # retain\n",
                "Reusing an approved old revision never overwrites newly installed YAML");
    }
    {
        TemporaryProject competing;
        const auto path = competing.root / "records/rooms/fast.yaml";
        const std::string before = "id: fast\nlabel: Old\n";
        write(path, before);
        YamlTransactionService writer(competing.root);
        const auto plan =
            writer.prepare({change("records/rooms/fast.yaml", before, "/label", "\"New\"")},
                           TransactionDecision::KeepComments);
        require(plan.accepted, "Contention probe prepares a real existing source");
        writer.set_single_file_hook_for_certification([&](YamlSingleFilePhase phase) {
            if (phase != YamlSingleFilePhase::Staged)
                return;
            require(probe_competing_writer(executable, competing.root),
                    "A competing journal writer cannot enter during single-file Save");
            write(path, "id: fast\nlabel: External\n");
        });
        const auto rejected = writer.commit_single_file(plan, TransactionDecision::KeepComments);
        require(!rejected.accepted && rejected.error.starts_with("WORKSPACE_REVISION_CONFLICT") &&
                    read(path) == "id: fast\nlabel: External\n" && writer.recover().accepted,
                "A replacement between preparation and rename retains external bytes");
        require(fs::directory_iterator(competing.root / ".noveltea/transactions") ==
                    fs::directory_iterator{},
                "Rejected Save cleans its temporary stage without leaving a journal");
    }
    {
        TemporaryProject missing;
        const auto path = missing.root / "records/rooms/fast.yaml";
        const std::string original = "id: fast\nlabel: Old\n";
        write(path, original);
        YamlTransactionService writer(missing.root);
        const auto prepared =
            writer.prepare({change("records/rooms/fast.yaml", original, "/label", "\"New\"")},
                           TransactionDecision::KeepComments);
        require(prepared.accepted, "Missing-file probe prepares a valid existing source");
        fs::remove(path);
        const auto gone = writer.commit_single_file(prepared, TransactionDecision::KeepComments);
        require(!gone.accepted && gone.error.starts_with("WORKSPACE_REVISION_CONFLICT") &&
                    !fs::exists(path),
                "Single-file Save cannot recreate a removed external source");
#ifndef _WIN32
        const auto outside = missing.root / "unrelated.yaml";
        write(outside, "id: unrelated\nlabel: User bytes\n");
        fs::create_symlink(outside, path);
        const auto replaced =
            writer.commit_single_file(prepared, TransactionDecision::KeepComments);
        require(!replaced.accepted && !replaced.error.empty() && fs::is_symlink(path) &&
                    read(outside) == "id: unrelated\nlabel: User bytes\n",
                "Single-file Save rejects symlink replacement without following user data");
#endif
        const std::string malformed = "id: [not closed\n";
        fs::remove(path);
        write(path, malformed);
        const auto bad_plan =
            writer.prepare({change("records/rooms/fast.yaml", malformed, "/label", "\"New\"")},
                           TransactionDecision::KeepComments);
        require(
            !bad_plan.accepted &&
                !writer.commit_single_file(bad_plan, TransactionDecision::KeepComments).accepted &&
                read(path) == malformed,
            "Malformed original YAML cannot bypass semantic and comment preparation");
    }
    for (const auto phase :
         {YamlSingleFilePhase::BeforeStageSync, YamlSingleFilePhase::Staged,
          YamlSingleFilePhase::Installed, YamlSingleFilePhase::BeforeDirectorySync,
          YamlSingleFilePhase::DirectorySynced}) {
        TemporaryProject failed;
        const auto path = failed.root / "records/rooms/fast.yaml";
        const std::string original = "id: fast\nlabel: Old\n";
        write(path, original);
        YamlTransactionService writer(failed.root);
        const auto plan =
            writer.prepare({change("records/rooms/fast.yaml", original, "/label", "\"New\"")},
                           TransactionDecision::KeepComments);
        require(plan.accepted, "Failure injection prepares a valid Room Save");
        writer.set_single_file_hook_for_certification([phase](YamlSingleFilePhase hit) {
            if (hit == phase)
                throw std::runtime_error("Injected single-file failure");
        });
        const auto rejected = writer.commit_single_file(plan, TransactionDecision::KeepComments);
        const bool installed = phase == YamlSingleFilePhase::Installed ||
                               phase == YamlSingleFilePhase::BeforeDirectorySync ||
                               phase == YamlSingleFilePhase::DirectorySynced;
        require(!rejected.accepted && rejected.error == "Injected single-file failure" &&
                    read(path) == (installed ? "id: fast\nlabel: New\n" : original) &&
                    writer.recover().accepted &&
                    fs::directory_iterator(failed.root / ".noveltea/transactions") ==
                        fs::directory_iterator{},
                "Failure around file and directory sync retains old or new entire bytes");
    }
#ifndef _WIN32
    for (const auto phase :
         {YamlSingleFilePhase::Staged, YamlSingleFilePhase::Installed,
          YamlSingleFilePhase::BeforeDirectorySync, YamlSingleFilePhase::DirectorySynced}) {
        TemporaryProject crashed;
        const auto path = crashed.root / "records/rooms/fast.yaml";
        const std::string original = "id: fast\nlabel: Old\n";
        write(path, original);
        YamlTransactionService writer(crashed.root);
        const auto plan =
            writer.prepare({change("records/rooms/fast.yaml", original, "/label", "\"New\"")},
                           TransactionDecision::KeepComments);
        require(plan.accepted, "Crash injection prepares existing YAML");
        const auto child = fork();
        require(child >= 0, "Fork single-file crash probe");
        if (child == 0) {
            YamlTransactionService dying(crashed.root);
            dying.set_single_file_hook_for_certification([phase](YamlSingleFilePhase hit) {
                if (hit == phase)
                    _exit(93);
            });
            (void)dying.commit_single_file(plan, TransactionDecision::KeepComments);
            _exit(94);
        }
        int status = 0;
        require(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
                    WEXITSTATUS(status) == 93,
                "Single-file crash probe exits at requested boundary");
        require(writer.recover().accepted,
                "Recovery reclaims crashed writer and orphan single-file stage");
        const bool installed = phase != YamlSingleFilePhase::Staged;
        require(read(path) == (installed ? "id: fast\nlabel: New\n" : original) &&
                    fs::directory_iterator(crashed.root / ".noveltea/transactions") ==
                        fs::directory_iterator{},
                "Crash leaves a complete old/new YAML source and no orphan stage");
    }
    {
        TemporaryProject abandoned;
        const auto a = abandoned.root / "records/rooms/a.yaml";
        const auto b = abandoned.root / "records/rooms/b.yaml";
        const auto c = abandoned.root / "records/rooms/c.yaml";
        const std::string original_a = "id: a\nlabel: Old A\n";
        const std::string original_b = "id: b\nlabel: Old B\n";
        const std::string original_c = "id: c\nlabel: Old C\n";
        write(a, original_a);
        write(b, original_b);
        write(c, original_c);
        YamlTransactionService writer(abandoned.root);
        const auto journal =
            writer.prepare({change("records/rooms/a.yaml", original_a, "/label", "\"New A\""),
                            change("records/rooms/b.yaml", original_b, "/label", "\"New B\"")},
                           TransactionDecision::KeepComments);
        require(journal.accepted, "Abandoned multi-target journal prepares correctly");
        const auto child = fork();
        require(child >= 0, "Fork abandoned journal probe");
        if (child == 0) {
            YamlTransactionService dying(abandoned.root);
            dying.set_durability_hook_for_certification([](YamlDurabilityPhase phase) {
                if (phase == YamlDurabilityPhase::PreparedPublished)
                    _exit(95);
            });
            (void)dying.commit(journal, TransactionDecision::KeepComments);
            _exit(96);
        }
        int status = 0;
        require(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
                    WEXITSTATUS(status) == 95,
                "Abandoned journal probe leaves a real prepared transaction");
        const auto fast_plan =
            writer.prepare({change("records/rooms/c.yaml", original_c, "/label", "\"New C\"")},
                           TransactionDecision::KeepComments);
        require(fast_plan.accepted,
                "Fast Save prepares an independent source after crashed journal");
        const auto fast_commit =
            writer.commit_single_file(fast_plan, TransactionDecision::KeepComments);
        require(fast_commit.accepted,
                "Fast Save reclaims abandoned journal writer: " + fast_commit.error);
        require(read(a) == original_a, "Abandoned multi-owner target A changed: " + read(a));
        require(read(b) == original_b, "Abandoned multi-owner target B changed: " + read(b));
        require(read(c).find("New C") != std::string::npos,
                "Fast Save did not install independent source C: " + read(c));
        const auto recovered = writer.recover();
        require(recovered.accepted,
                "Recovered fast Save leaves no stale journal: " + recovered.error);
    }
#endif
#ifndef _WIN32
    // The writer process dies at every durable journal boundary. Recovery
    // must roll back prepared generations, roll forward committed generations,
    // and never report a torn multi-owner Save. This exercises actual process
    // death rather than an exception unwound through normal transaction code.
    for (const auto phase :
         {YamlDurabilityPhase::BlobsDurable, YamlDurabilityPhase::PreparedPublished,
          YamlDurabilityPhase::AllTargetsInstalled, YamlDurabilityPhase::CommittedPublished,
          YamlDurabilityPhase::CleanupComplete}) {
        TemporaryProject crashed;
        const auto a = crashed.root / "records/rooms/one.yaml";
        const auto b = crashed.root / "records/rooms/two.yaml";
        const std::string before_a = "id: one\nlabel: Before A # preserved\n";
        const std::string before_b = "id: two\nlabel: Before B\n";
        write(a, before_a);
        write(b, before_b);
        YamlTransactionService writer(crashed.root);
        const auto plan =
            writer.prepare({change("records/rooms/one.yaml", before_a, "/label", "\"After A\""),
                            change("records/rooms/two.yaml", before_b, "/label", "\"After B\"")},
                           TransactionDecision::KeepComments);
        require(plan.accepted && plan.targets.size() == 2,
                "Crash-boundary certification requires two physical source owners");
        const auto child = fork();
        require(child >= 0, "Fork crash-boundary certification process");
        if (child == 0) {
            YamlTransactionService dying_writer(crashed.root);
            dying_writer.set_durability_hook_for_certification([phase](YamlDurabilityPhase hit) {
                if (hit == phase)
                    _exit(91);
            });
            (void)dying_writer.commit(plan, TransactionDecision::KeepComments);
            _exit(92);
        }
        int status = 0;
        require(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
                    WEXITSTATUS(status) == 91,
                "Crash probe must terminate at its requested durability boundary");
        require(writer.recover().accepted,
                "Restart must resolve every abandoned durable journal phase");
        const bool committed = phase == YamlDurabilityPhase::CommittedPublished ||
                               phase == YamlDurabilityPhase::CleanupComplete;
        require(
            (committed ? read(a).find("After A") != std::string::npos : read(a) == before_a) &&
                (committed ? read(b).find("After B") != std::string::npos : read(b) == before_b) &&
                (committed || read(a).find("# preserved") != std::string::npos),
            "Recovered sources must be entirely pre-commit or entirely committed");
        require(writer.recover().accepted &&
                    std::none_of(fs::directory_iterator(crashed.root / ".noveltea/transactions"),
                                 fs::directory_iterator{}, [](const auto&) { return true; }),
                "Recovered writer must leave no unpublished stages, locks or journals");
    }
#endif
    TemporaryProject temp;
    YamlTransactionService writer(temp.root);
    const auto first = temp.root / "records/rooms/one.yaml";
    const auto second = temp.root / "records/rooms/two.yaml";
    const std::string source_a =
        "id: one\nlabel: First # owned prose\nmode: changed # intentional default\n";
    const std::string source_b = "id: two\nlabel: Second\n";
    write(first, source_a);
    write(second, source_b);
    write(temp.root / "unrelated.bin", std::string_view("\0binary", 7));

    // CRLF and LF must preserve identical comment text during formatting.
    // Exact revision/CAS still works on original bytes, and a changed comment
    // must never be accepted as a formatting-only transaction.
    const auto crlf_path = temp.root / "records/rooms/crlf.yaml";
    const std::string crlf_source =
        "# header comment\r\nid: crlf\r\nlabel: Value # inline comment\r\n";
    write(crlf_path, crlf_source);
    const auto formatted_crlf = format_yaml_source(crlf_source);
    require(formatted_crlf.accepted && formatted_crlf.source.find('\r') == std::string::npos,
            "Native YAML formatter emits normalized LF from CRLF input");
    YamlTransactionTarget crlf_format;
    crlf_format.path = "records/rooms/crlf.yaml";
    crlf_format.expected_revision = exact_source_revision(crlf_source);
    crlf_format.baseline_source = crlf_source;
    crlf_format.replacement_source = formatted_crlf.source;
    const auto crlf_prepared = writer.prepare({crlf_format}, TransactionDecision::KeepComments);
    require(crlf_prepared.accepted && crlf_prepared.targets.size() == 1,
            "CRLF source comments survive a formatting-only LF conversion");
    require(writer.commit(crlf_prepared, TransactionDecision::KeepComments).accepted &&
                read(crlf_path) == formatted_crlf.source,
            "CRLF formatting commits without changing comment text");
    const auto second_format = format_yaml_source(read(crlf_path));
    require(second_format.accepted && second_format.source == read(crlf_path),
            "Normalized YAML formatting is idempotent");
    write(crlf_path, crlf_source);
    const auto altered_comment = formatted_crlf.source.find("# inline comment");
    require(altered_comment != std::string::npos,
            "Formatted CRLF fixture retains the inline comment");
    auto tampered = formatted_crlf.source;
    tampered.replace(altered_comment, std::string("# inline comment").size(), "# altered comment");
    crlf_format.replacement_source = tampered;
    const auto rejected_comments = writer.prepare({crlf_format}, TransactionDecision::KeepComments);
    require(!rejected_comments.accepted &&
                rejected_comments.error == "YAML formatting must preserve all comment text." &&
                read(crlf_path) == crlf_source,
            "Formatting still rejects real comment text changes without writing");

    // Hash-prefixed scalar values are not comment text. In particular the
    // Composition color input can be authored inside a flow mapping which
    // formatting expands to block notation.
    const auto color_path = temp.root / "records/rooms/color.yaml";
    const std::string color_source =
        "id: color\nlabel: Color\ndata: {tint: \"#10203080\"} # preserve color comment\n";
    write(color_path, color_source);
    const auto formatted_color = format_yaml_source(color_source);
    require(formatted_color.accepted, "Color flow mapping formats without changing scalar data");
    YamlTransactionTarget color_format;
    color_format.path = "records/rooms/color.yaml";
    color_format.baseline_source = color_source;
    color_format.expected_revision = exact_source_revision(color_source);
    color_format.replacement_source = formatted_color.source;
    const auto color_prepared = writer.prepare({color_format}, TransactionDecision::KeepComments);
    require(color_prepared.accepted, "Hash-prefixed scalar permits formatting-only transaction");
    auto changed_color_comment = formatted_color.source;
    const auto color_comment = changed_color_comment.find("# preserve color comment");
    require(color_comment != std::string::npos, "Color formatting preserves the real comment");
    changed_color_comment.replace(color_comment, std::string("# preserve color comment").size(),
                                  "# changed color comment");
    color_format.replacement_source = changed_color_comment;
    const auto rejected_color_comment =
        writer.prepare({color_format}, TransactionDecision::KeepComments);
    require(!rejected_color_comment.accepted &&
                rejected_color_comment.error == "YAML formatting must preserve all comment text.",
            "A real comment following a hash-prefixed scalar cannot be changed");

    // Native staged text sources are not YAML. They still need the identical
    // exact-revision lock/journal/recovery guarantees as Project authoring.
    const auto script = temp.root / "scripts/game.lua";
    write(script, "return 1\n");
    YamlTransactionTarget text_change;
    text_change.path = "scripts/game.lua";
    text_change.baseline_source = "return 1\n";
    text_change.expected_revision = exact_source_revision(text_change.baseline_source);
    text_change.raw_text_source = "return 2 -- full-source edit\n";
    const auto text_prepared = writer.prepare({text_change}, TransactionDecision::KeepComments);
    require(text_prepared.accepted && text_prepared.targets.size() == 1,
            "Native raw text preflight accepts tracked script content without a YAML parse");
    require(writer.commit(text_prepared, TransactionDecision::KeepComments).accepted &&
                read(script) == *text_change.raw_text_source,
            "Raw Lua Save is durable and retains exact edited bytes");
    require(!writer.commit(text_prepared, TransactionDecision::KeepComments).accepted,
            "A raw text Save approval cannot replay over its newly published source");
    // Source transactions publish canonical XXH3-128 revisions.
    text_change.baseline_source = read(script);
    text_change.expected_revision = noveltea::core::xxh3_128_revision(text_change.baseline_source);
    text_change.raw_text_source = "return 25 -- xxh revision\n";
    const auto xxh_prepared = writer.prepare({text_change}, TransactionDecision::KeepComments);
    require(xxh_prepared.accepted && xxh_prepared.targets.size() == 1 &&
                xxh_prepared.targets.front().before_revision == text_change.expected_revision &&
                xxh_prepared.targets.front().after_revision ==
                    noveltea::core::xxh3_128_revision(*text_change.raw_text_source) &&
                writer.commit(xxh_prepared, TransactionDecision::KeepComments).accepted &&
                read(script) == *text_change.raw_text_source,
            "XXH3-128 source precondition commits through native transaction journal");
    text_change.baseline_source = read(script);
    text_change.expected_revision =
        "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    text_change.raw_text_source = "return 26 -- retired source precondition\n";
    const auto legacy_prepared = writer.prepare({text_change}, TransactionDecision::KeepComments);
    require(!legacy_prepared.accepted && read(script) == text_change.baseline_source,
            "Retired SHA-256 source preconditions cannot authorize any mutation");
    text_change.baseline_source = read(script);
    text_change.expected_revision = exact_source_revision(text_change.baseline_source);
    text_change.raw_text_source = text_change.baseline_source;
    const auto legacy_unchanged = writer.prepare({text_change}, TransactionDecision::KeepComments);
    require(legacy_unchanged.accepted && legacy_unchanged.targets.empty(),
            "Canonical source revision does not fabricate a no-op write");
    auto wrong_xxh = text_change;
    wrong_xxh.baseline_source = read(script);
    wrong_xxh.expected_revision = "xxh3-128:" + std::string(32, '0');
    require(!writer.prepare({wrong_xxh}, TransactionDecision::KeepComments).accepted,
            "Wrong-algorithm-content revisions cannot authorize a source transaction");
    text_change.baseline_source = read(script);
    text_change.expected_revision = exact_source_revision(text_change.baseline_source);
    text_change.raw_text_source = "return 3\n";
    const auto text_stale = writer.prepare({text_change}, TransactionDecision::KeepComments);
    require(text_stale.accepted, "Raw text stale-revision fixture is prepared");
    write(script, "return external\n");
    require(!writer.commit(text_stale, TransactionDecision::KeepComments).accepted &&
                read(script) == "return external\n",
            "Raw text Save refuses an intervening physical source change");
    text_change.path = "scripts/../../outside.lua";
    require(!writer.prepare({text_change}, TransactionDecision::KeepComments).accepted,
            "Raw text Save refuses a path traversal");

    auto edit_a = change("records/rooms/one.yaml", source_a, "/label", "\"Updated\"");
    const auto reviewed = writer.prepare({edit_a}, TransactionDecision::KeepComments);
    require(reviewed.accepted && reviewed.targets.size() == 1 &&
                std::find(reviewed.targets.front().affected_comments.begin(),
                          reviewed.targets.front().affected_comments.end(),
                          "/label") != reviewed.targets.front().affected_comments.end(),
            "Comment preflight reports the exact changed annotated field");
    require(!writer.commit(reviewed, TransactionDecision::Cancel).accepted &&
                read(first) == source_a,
            "Cancel does not perform a physical write");
    require(!writer.commit(reviewed, TransactionDecision::RemoveComments).accepted &&
                read(first) == source_a,
            "Keep/Remove decision change invalidates the reviewed approval");
    require(writer.commit(reviewed, TransactionDecision::KeepComments).accepted &&
                read(first).find("# owned prose") != std::string::npos && read(second) == source_b,
            "Keep preserves comments and leaves unrelated tracked YAML untouched");

    auto current = read(first);
    auto default_edit = change("records/rooms/one.yaml", current, "/mode", "\"default\"");
    default_edit.edits.front().omission_default_json = "\"default\"";
    auto kept_default = writer.prepare({default_edit}, TransactionDecision::KeepComments);
    require(kept_default.accepted &&
                writer.commit(kept_default, TransactionDecision::KeepComments).accepted &&
                read(first).find("mode: default") != std::string::npos &&
                read(first).find("# intentional default") != std::string::npos,
            "Keep preserves intentional explicitly commented sparse defaults");

    current = read(first);
    auto removed_comment =
        writer.prepare({change("records/rooms/one.yaml", current, "/label", "\"Plain\"")},
                       TransactionDecision::RemoveComments);
    require(removed_comment.accepted &&
                writer.commit(removed_comment, TransactionDecision::RemoveComments).accepted &&
                read(first).find("# owned prose") == std::string::npos,
            "Remove erases only comments owned by changed YAML fields");

    current = read(first);
    auto stale_review =
        writer.prepare({change("records/rooms/one.yaml", current, "/label", "\"Reviewed\"")},
                       TransactionDecision::KeepComments);
    require(stale_review.accepted, "Preflight before external revision edit succeeds");
    write(first, current + "agent: external\n");
    require(!writer.commit(stale_review, TransactionDecision::KeepComments).accepted &&
                read(first).find("agent: external") != std::string::npos,
            "External edit after approval fails revision-CAS without overwriting the change");
    auto rebased =
        writer.prepare({change("records/rooms/one.yaml", current, "/label", "\"Rebased\"")},
                       TransactionDecision::KeepComments);
    require(rebased.accepted &&
                writer.commit(rebased, TransactionDecision::KeepComments).accepted &&
                read(first).find("agent: external") != std::string::npos &&
                read(first).find("label: Rebased") != std::string::npos,
            "Disjoint external same-file edit survives source-aware rebase");
    require(!writer
                 .prepare({change("records/rooms/one.yaml", current, "/label", "\"Clobber\"")},
                          TransactionDecision::KeepComments)
                 .accepted,
            "Same-path external edit fails closed without overwriting agent changes");

    const auto before_group_a = read(first);
    const auto before_group_b = read(second);
    auto group =
        writer.prepare({change("records/rooms/one.yaml", before_group_a, "/label", "\"Group A\""),
                        change("records/rooms/two.yaml", before_group_b, "/label", "\"Group B\"")},
                       TransactionDecision::KeepComments);
    require(group.accepted && group.targets.size() == 2,
            "Independent changed tracked YAML files form one grouped transaction");
    writer.set_after_target_hook_for_certification([](std::size_t index) {
        if (index == 0)
            throw std::runtime_error("Simulated write failure");
    });
    require(!writer.commit(group, TransactionDecision::KeepComments).accepted &&
                read(first) == before_group_a && read(second) == before_group_b,
            "Failed grouped write restores every target through journal rollback");
    writer.set_after_target_hook_for_certification({});
    require(writer.commit(group, TransactionDecision::KeepComments).accepted &&
                read(first).find("Group A") != std::string::npos &&
                read(second).find("Group B") != std::string::npos &&
                read(temp.root / "unrelated.bin") == std::string_view("\0binary", 7),
            "Successful grouped commit atomically coordinates only selected physical paths");
    require(writer.recover().accepted, "Clean recovery performs no unnecessary transaction work");

    // Extraction is a new Stage owner and replacement of one Room's mount
    // stack in the same journal. In particular, a failed second write must
    // not leave a dangling mount or an orphan standalone Stage file.
    {
        const std::string room_path = "records/rooms/extract.yaml";
        const std::string stage_path = "records/stages/extracted.yaml";
        const std::string inline_source = "id: extract\nlabel: Extract\ndata:\n  stages:\n    - "
                                          "inline:\n        id: foreground\n        nodes: []\n";
        write(temp.root / room_path, inline_source);
        auto room_edit = change(room_path, inline_source, "/data/stages",
                                R"([{"slotId":"foreground","stage":"extracted"}])");
        YamlTransactionTarget stage_create;
        stage_create.path = stage_path;
        stage_create.expected_revision = "absent";
        stage_create.create_source =
            "id: extracted\nlabel: Extracted\ndata:\n  space: canvas-2d\n  nodes:\n    - id: "
            "camera\n      camera: { projection: canvas-2d }\n";
        const auto extraction =
            writer.prepare({room_edit, stage_create}, TransactionDecision::KeepComments);
        require(extraction.accepted && extraction.targets.size() == 2,
                "Extraction has exactly two physical YAML owners");
        writer.set_after_target_hook_for_certification([](std::size_t index) {
            if (index == 0)
                throw std::runtime_error("Injected failure after first extraction write");
        });
        require(
            !writer.commit(extraction, TransactionDecision::KeepComments).accepted &&
                read(temp.root / room_path) == inline_source && !fs::exists(temp.root / stage_path),
            "Extraction partial-write rollback restores inline source and removes created Stage");
        writer.set_after_target_hook_for_certification({});
        const auto extracted = writer.commit(extraction, TransactionDecision::KeepComments);
        require(extracted.accepted, "Extraction commit: " + extracted.error);
        const auto expected_mount =
            open_yaml_source("id: extract\nlabel: Extract\ndata:\n  stages:\n    - slotId: "
                             "foreground\n      stage: extracted\n");
        require(open_yaml_source(read(temp.root / room_path)).source_json ==
                        expected_mount.source_json &&
                    read(temp.root / stage_path) == *stage_create.create_source,
                "Extraction publishes the mount and standalone source together");
        const auto mounted_source = read(temp.root / room_path);
        auto restore_inline = change(room_path, mounted_source, "/data/stages",
                                     R"([{"inline":{"id":"foreground","nodes":[]}}])");
        YamlTransactionTarget stage_delete;
        stage_delete.path = stage_path;
        stage_delete.baseline_source = read(temp.root / stage_path);
        stage_delete.expected_revision = exact_source_revision(stage_delete.baseline_source);
        stage_delete.erase = true;
        const auto undo =
            writer.prepare({restore_inline, stage_delete}, TransactionDecision::KeepComments);
        require(undo.accepted && writer.commit(undo, TransactionDecision::KeepComments).accepted &&
                    open_yaml_source(read(temp.root / room_path)).source_json ==
                        open_yaml_source(inline_source).source_json &&
                    !fs::exists(temp.root / stage_path),
                "Persisted extraction Undo restores the inline owner and removes the Stage");
        auto redo_mount = change(room_path, read(temp.root / room_path), "/data/stages",
                                 R"([{"slotId":"foreground","stage":"extracted"}])");
        const auto redo =
            writer.prepare({redo_mount, stage_create}, TransactionDecision::KeepComments);
        require(redo.accepted && writer.commit(redo, TransactionDecision::KeepComments).accepted &&
                    open_yaml_source(read(temp.root / room_path)).source_json ==
                        open_yaml_source(mounted_source).source_json &&
                    read(temp.root / stage_path) == *stage_create.create_source,
                "Persisted extraction Redo recreates the same physical sources");
        require(!writer.prepare({stage_create}, TransactionDecision::KeepComments).accepted,
                "Stage creation CAS rejects a collision on the physical destination");
    }

    // An active writer has already published its journal and made one physical
    // rename. A second process must reject both recovery and another mutation,
    // without rolling back the first writer or terminating its process.
    const auto concurrent_before_a = read(first);
    const auto concurrent_before_b = read(second);
    auto concurrent_group = writer.prepare(
        {change("records/rooms/one.yaml", concurrent_before_a, "/label", "\"Parallel A\""),
         change("records/rooms/two.yaml", concurrent_before_b, "/label", "\"Parallel B\"")},
        TransactionDecision::KeepComments);
    require(concurrent_group.accepted, "Concurrent writer fixture prepares grouped changes");
    writer.set_after_target_hook_for_certification([&](std::size_t index) {
        if (index == 0)
            require(probe_competing_writer(executable, temp.root),
                    "Independent process must return BUSY during an active transaction");
    });
    require(writer.commit(concurrent_group, TransactionDecision::KeepComments).accepted &&
                read(first).find("Parallel A") != std::string::npos &&
                read(second).find("Parallel B") != std::string::npos &&
                !fs::exists(temp.root / "records/rooms/concurrent-probe.yaml"),
            "Active grouped writer survives independent process contention with exact bytes");
    writer.set_after_target_hook_for_certification({});
    require(writer.recover().accepted, "Successful concurrent transaction leaves no journal");

    const auto blank = temp.root / "records/rooms/new.yaml";
    YamlTransactionTarget created;
    created.path = "records/rooms/new.yaml";
    created.expected_revision = "absent";
    created.create_source = "id: new\nlabel: Created\n";
    auto create_plan = writer.prepare({created}, TransactionDecision::KeepComments);
    require(create_plan.accepted &&
                writer.commit(create_plan, TransactionDecision::KeepComments).accepted &&
                read(blank) == *created.create_source,
            "Tracked source creation participates in journal and absent CAS");
    YamlTransactionTarget erased;
    erased.path = created.path;
    erased.baseline_source = read(blank);
    erased.expected_revision = exact_source_revision(erased.baseline_source);
    erased.erase = true;
    const auto erase_plan = writer.prepare({erased}, TransactionDecision::KeepComments);
    require(erase_plan.accepted &&
                writer.commit(erase_plan, TransactionDecision::KeepComments).accepted &&
                !fs::exists(blank),
            "Explicit deletion participates in grouped atomic source transactions");

    // Binary Asset trash is a typed native transaction, not a YAML edit or a
    // second best-effort filesystem operation after the metadata is saved.
    const auto binary = temp.root / "assets/imports/certified.bin";
    const auto trashed =
        temp.root / ".noveltea/trash/assets/certified/assets/imports/certified.bin";
    const std::string binary_bytes("\0asset\xff", 7);
    write(binary, binary_bytes);
    YamlTransactionTarget asset_delete;
    asset_delete.path = "assets/imports/certified.bin";
    asset_delete.expected_revision = noveltea::core::xxh3_128_revision(binary_bytes);
    asset_delete.baseline_source = binary_bytes;
    asset_delete.erase = true;
    asset_delete.raw_asset_file = true;
    YamlTransactionTarget asset_create;
    asset_create.path = ".noveltea/trash/assets/certified/assets/imports/certified.bin";
    asset_create.expected_revision = "absent";
    asset_create.create_source = binary_bytes;
    asset_create.raw_asset_file = true;
    require(!writer.prepare({asset_create}, TransactionDecision::KeepComments).targets.empty(),
            "Admitted binary Asset may be written into Project trash");
    auto binary_plan =
        writer.prepare({asset_delete, asset_create}, TransactionDecision::KeepComments);
    require(binary_plan.accepted && binary_plan.targets.size() == 2,
            "Binary trash source and destination share one exact-CAS approval");
    writer.set_after_target_hook_for_certification([](std::size_t index) {
        if (index == 0)
            throw std::runtime_error("Simulated binary trash publication failure");
    });
    require(!writer.commit(binary_plan, TransactionDecision::KeepComments).accepted &&
                read(binary) == binary_bytes && !fs::exists(trashed),
            "Partial binary trash publication rolls back both source and destination");
    writer.set_after_target_hook_for_certification({});
    write(binary, "external edit");
    require(!writer.commit(binary_plan, TransactionDecision::KeepComments).accepted &&
                read(binary) == "external edit" && !fs::exists(trashed),
            "Binary Asset trash commit rejects an external edit after preflight");
    write(binary, binary_bytes);
    require(writer.commit(binary_plan, TransactionDecision::KeepComments).accepted &&
                !fs::exists(binary) && read(trashed) == binary_bytes,
            "Binary Asset trash persists exactly through native journal");
    require(!writer
                 .prepare({YamlTransactionTarget{.path = ".noveltea/trash/other.bin",
                                                 .expected_revision = "absent",
                                                 .create_source = binary_bytes,
                                                 .raw_asset_file = true}},
                          TransactionDecision::KeepComments)
                 .accepted,
            "Binary journal rejects paths outside admitted Asset and Asset-trash roots");
    YamlTransactionTarget asset_restore;
    asset_restore.path = asset_create.path;
    asset_restore.expected_revision = noveltea::core::xxh3_128_revision(binary_bytes);
    asset_restore.baseline_source = binary_bytes;
    asset_restore.erase = true;
    asset_restore.raw_asset_file = true;
    asset_delete.erase = false;
    asset_delete.expected_revision = "absent";
    asset_delete.create_source = binary_bytes;
    asset_delete.baseline_source.clear();
    auto restore_plan =
        writer.prepare({asset_restore, asset_delete}, TransactionDecision::KeepComments);
    require(restore_plan.accepted &&
                writer.commit(restore_plan, TransactionDecision::KeepComments).accepted &&
                read(binary) == binary_bytes && !fs::exists(trashed),
            "Binary Asset restoration uses the same journal with absent destination CAS");

    const auto invalid = temp.root / "records/rooms/invalid.yaml";
    write(invalid, "broken: [\n");
    writer.set_invalid_sources({"records/rooms/invalid.yaml"}, false);
    const auto unaffected = read(first);
    auto independent_save = writer.prepare(
        {change("records/rooms/one.yaml", unaffected, "/label", "\"Still allowed\"")},
        TransactionDecision::KeepComments);
    require(independent_save.accepted &&
                writer.commit(independent_save, TransactionDecision::KeepComments).accepted,
            "Attributable invalid source does not block unrelated tracked YAML Save");
    require(!writer
                 .prepare({change("records/rooms/invalid.yaml", read(invalid), "/broken", "true")},
                          TransactionDecision::KeepComments)
                 .accepted,
            "Directly affected invalid physical source cannot be written");
    writer.set_invalid_sources({}, true);
    require(!writer
                 .prepare({change("records/rooms/one.yaml", read(first), "/label", "\"Blocked\"")},
                          TransactionDecision::KeepComments)
                 .accepted,
            "Unattributed structural uncertainty conservatively blocks all writes");
    writer.set_invalid_sources({}, false);

    const auto busy = temp.root / ".noveltea/transactions/.writer-lock";
    fs::create_directories(busy);
    write(busy / "owner.json", "{\"ownerToken\":\"other\",\"pid\":" +
                                   std::to_string(
#ifdef _WIN32
                                       GetCurrentProcessId()
#else
                                       getpid()
#endif
                                           ) +
                                   ",\"operationLabel\":\"busy\",\"transactionId\":null}\n");
    const auto busy_source = read(first);
    const auto busy_plan =
        writer.prepare({change("records/rooms/one.yaml", busy_source, "/label", "\"Busy\"")},
                       TransactionDecision::KeepComments);
    require(busy_plan.accepted &&
                !writer.commit(busy_plan, TransactionDecision::KeepComments).accepted &&
                read(first) == busy_source,
            "Concurrent live writer lock blocks mutation, without unsafe lock reclamation");
    const auto unfinished = temp.root / ".noveltea/transactions/.preparing-active";
    write(unfinished / "after/0", "unpublished temporary source");
    require(probe_competing_writer(executable, temp.root) && fs::exists(unfinished) &&
                read(first) == busy_source,
            "Independent writer cannot recover an active lock's staging directory");
    fs::remove(busy / "owner.json");
    const auto initializing_writer = writer.commit(busy_plan, TransactionDecision::KeepComments);
    require(!initializing_writer.accepted &&
                initializing_writer.error.find("WORKSPACE_BUSY") != std::string::npos &&
                read(first) == busy_source,
            "Concurrent writer without an installed owner is busy, not a failed YAML read");
    require(probe_competing_writer(executable, temp.root) && fs::exists(unfinished),
            "Missing owner.json during lock publication is BUSY in another process");
    fs::remove_all(busy);
    require(writer.recover().accepted && !fs::exists(unfinished) &&
                !fs::exists(temp.root / "records/rooms/concurrent-probe.yaml"),
            "Recovery after lock release removes only unpublished staging bytes");
    YamlTransactionTarget resumed;
    resumed.path = "records/rooms/concurrent-probe.yaml";
    resumed.expected_revision = "absent";
    resumed.create_source = "id: concurrent-probe\nlabel: Contender\n";
    const auto resumed_plan = writer.prepare({resumed}, TransactionDecision::KeepComments);
    require(resumed_plan.accepted &&
                writer.commit(resumed_plan, TransactionDecision::KeepComments).accepted &&
                read(temp.root / resumed.path) == *resumed.create_source,
            "Writer can publish normally after the competing lock is released");
    fs::remove(temp.root / resumed.path);

#ifndef _WIN32
    // A real process death exercises a crash between target rename and the
    // completion marker, not just a catchable exception and graceful rollback.
    const auto crash_before_a = read(first);
    const auto crash_before_b = read(second);
    const auto crash_plan = writer.prepare(
        {change("records/rooms/one.yaml", crash_before_a, "/label", "\"After Crash A\""),
         change("records/rooms/two.yaml", crash_before_b, "/label", "\"After Crash B\"")},
        TransactionDecision::KeepComments);
    require(crash_plan.accepted, "Crash group prepared against two exact revisions");
    const auto child = fork();
    require(child >= 0, "Cannot fork native crash-certification process");
    if (child == 0) {
        YamlTransactionService child_writer(temp.root);
        child_writer.set_after_target_hook_for_certification([](std::size_t index) {
            if (index == 0)
                _exit(91);
        });
        (void)child_writer.commit(crash_plan, TransactionDecision::KeepComments);
        _exit(92);
    }
    int status = 0;
    require(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 91,
            "Crash fault occurs after first physical rename while lock/journal remain");
    require(read(first) != crash_before_a && read(second) == crash_before_b,
            "Crash left a physically partial group for journal recovery");
    // The entire target list was durable before any physical write. A crash
    // after the first rename must be recoverable without a per-target journal
    // rewrite or a separately persisted "writing" state.
    std::size_t prepared_journals = 0;
    for (const auto& entry : fs::directory_iterator(temp.root / ".noveltea/transactions")) {
        if (!entry.is_directory() || !fs::is_regular_file(entry.path() / "manifest.json"))
            continue;
        const auto manifest = read(entry.path() / "manifest.json");
        if (manifest.find("\"state\":\"prepared\"") != std::string::npos &&
            manifest.find("\"completedTargets\":[]") != std::string::npos)
            ++prepared_journals;
    }
    require(prepared_journals == 1,
            "Crash recovery must not depend on eagerly persisted progress markers");
    require(writer.recover().accepted && read(first) == crash_before_a &&
                read(second) == crash_before_b,
            "Dead writer lock is reclaimed and incomplete journal rolled back exactly");

    const auto other_child = fork();
    require(other_child >= 0, "Cannot fork unknown-edit recovery test");
    if (other_child == 0) {
        YamlTransactionService child_writer(temp.root);
        child_writer.set_after_target_hook_for_certification([](std::size_t index) {
            if (index == 0)
                _exit(91);
        });
        (void)child_writer.commit(crash_plan, TransactionDecision::KeepComments);
        _exit(92);
    }
    require(waitpid(other_child, &status, 0) == other_child && WIFEXITED(status) &&
                WEXITSTATUS(status) == 91,
            "Second crash produces orphan journal for conflict qualification");
    write(first, "id: one\nlabel: Independent agent write\n");
    require(!writer.recover().accepted &&
                read(first) == "id: one\nlabel: Independent agent write\n" &&
                read(second) == crash_before_b,
            "Unknown post-crash external edit retains journal and never overwrites source");
    // Recovery remains possible after manually restoring a journal-known target revision.
    write(first, crash_before_a);
    require(writer.recover().accepted && read(first) == crash_before_a,
            "Repeated recovery resumes from an exact known physical source state");
#endif

    const auto malformed = temp.root / ".noveltea/transactions/invalid-journal";
    const auto preparation = temp.root / ".noveltea/transactions/.preparing-crashed-stage";
    write(preparation / "after/0", "staged but unpublished source");
    require(writer.recover().accepted && !fs::exists(preparation),
            "Unpublished interrupted staging cannot block recovery or alter tracked sources");
    write(malformed / "manifest.json", "{\"bad\":true}");
    require(!writer.recover().accepted && fs::exists(malformed),
            "Unknown or malformed crash journal fails closed without erasing recovery evidence");
    fs::remove_all(malformed);
}
} // namespace

int main(int argc, char** argv)
{
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--probe-locked-project")
            return probe_locked_project(fs::path(argv[2]));
        require(argc == 1, "Unexpected native YAML transaction certification arguments");
        certify(fs::absolute(fs::path(argv[0])));
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Native YAML transaction certification failed: " << e.what() << '\n';
        return 1;
    }
}
