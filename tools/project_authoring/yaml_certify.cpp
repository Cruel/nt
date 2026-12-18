#include "yaml_codec.hpp"
#include "diagnostic_location_index.hpp"

#include <jsoncons/json.hpp>

#include <iostream>
#include <iterator>
#include <string>
#include <vector>

using noveltea::authoring::edit_yaml_source;
using noveltea::authoring::open_yaml_source;
using noveltea::authoring::YamlCommentDisposition;
using noveltea::authoring::YamlEditOperation;
using noveltea::authoring::YamlValueEdit;

namespace {
int failures = 0;
void require(bool ok, const std::string& description)
{
    if (!ok) {
        std::cerr << "FAIL: " << description << '\n';
        ++failures;
    }
}
} // namespace

int main(int argc, char** argv)
{
    // The standalone certification executable exposes the exact same host-only native
    // codec to the TypeScript Project Workspace differential suite.
    if (argc > 1) {
        if (std::string_view(argv[1]) != "--open" && std::string_view(argv[1]) != "--edit")
            return 2;
        const std::string source{std::istreambuf_iterator<char>(std::cin),
                                 std::istreambuf_iterator<char>()};
        noveltea::authoring::YamlSourceResult result;
        if (std::string_view(argv[1]) == "--open" && argc == 2) {
            result = open_yaml_source(source);
        } else if (std::string_view(argv[1]) == "--edit" && argc >= 4 && argc <= 6) {
            YamlValueEdit edit{argv[2], argv[3]};
            if (argc >= 5) {
                if (std::string_view(argv[4]) != "Keep" && std::string_view(argv[4]) != "Remove")
                    return 2;
                edit.comments = std::string_view(argv[4]) == "Remove"
                                    ? YamlCommentDisposition::Remove
                                    : YamlCommentDisposition::Keep;
            }
            if (argc == 6)
                edit.omission_default_json = argv[5];
            result = edit_yaml_source(source, {edit});
        } else {
            return 2;
        }
        jsoncons::ojson output = jsoncons::ojson::object();
        output.insert_or_assign("accepted", result.accepted);
        // Rejected input may contain invalid UTF-8; never serialize those bytes into JSON.
        output.insert_or_assign("source", result.accepted ? result.source : "");
        if (result.accepted) {
            output.insert_or_assign("value", jsoncons::ojson::parse(result.source_json));
            auto locations = jsoncons::ojson::array();
            for (const auto& location : result.locations) {
                auto item = jsoncons::ojson::object();
                item.insert_or_assign("path", location.path);
                item.insert_or_assign("begin", location.begin);
                item.insert_or_assign("end", location.end);
                item.insert_or_assign("line", location.line);
                item.insert_or_assign("column", location.column);
                item.insert_or_assign("hasComment", location.has_comment);
                locations.push_back(std::move(item));
            }
            output.insert_or_assign("locations", std::move(locations));
        } else {
            output.insert_or_assign("error", result.error);
            if (result.error_offset)
                output.insert_or_assign("offset", *result.error_offset);
        }
        std::cout << output.to_string() << '\n';
        return 0;
    }
    const std::string room = "# Room author notes\n"
                             "id: station\n"
                             "label: Station # source label\n"
                             "data:\n"
                             "  description: A small station\n"
                             "  exits:\n"
                             "    - id: door\n"
                             "      destination: corridor # route note\n"
                             "    - id: hatch\n"
                             "      destination: basement\n"
                             "  presentationSpace:\n"
                             "    edgePolicy: contain # explicit default\n"
                             "    views: []\n";
    const auto text = open_yaml_source("lines:\n"
                                       "  - id: first\n"
                                       "    text: '[Draft]'\n"
                                       "  - text:\n"
                                       "      markup: active-text\n"
                                       "      text: Hello\n"
                                       "  - text:\n"
                                       "      localized: intro.hello\n"
                                       "  - text:\n"
                                       "      lua: return 'hello'\n");
    using noveltea::authoring::DiagnosticLocationPolicy;
    for (const auto policy : {DiagnosticLocationPolicy::Saved, DiagnosticLocationPolicy::Working}) {
        noveltea::authoring::DiagnosticLocationIndex index(text, policy);
        const auto check = [&](std::string_view path, unsigned line, unsigned column) {
            const auto at = index.resolve(path);
            require(at && at->line == line && at->column == column,
                    "Exact YAML coordinates for " + std::string(path));
        };
        // Quoted scalar provenance points to its payload, not the opening quote.
        check("/lines/@first/text/source/text", 3, 12);
        check("/lines/1/text/source/text", 6, 13);
        check("/lines/2/text/source/key", 8, 18);
        check("/lines/3/text/source/source", 10, 12);
    }
    const auto opened = open_yaml_source(room);
    require(opened.accepted, "nested Room YAML opens");
    // Cache ownership is scoped. Exact bytes (not a file name, timestamp, or
    // semantic JSON equivalence) identify parsed source and YAML locations.
    noveltea::authoring::YamlDecodeCache decoded;
    {
        noveltea::authoring::ScopedYamlDecodeCache scope(decoded);
        const auto cached = open_yaml_source(room);
        require(cached.accepted && cached.source_json == opened.source_json &&
                    cached.locations.size() == opened.locations.size() &&
                    decoded.results.size() == 1,
                "Project cache retains the complete exact-byte YAML decode");
        require(open_yaml_source(room).source_json == cached.source_json &&
                    decoded.results.size() == 1,
                "Repeated parsing of identical source reuses the cached result");
        const auto changed = open_yaml_source(room + "# changed source\n");
        require(changed.accepted && decoded.results.size() == 2 && changed.source != cached.source,
                "Changed physical bytes cannot alias a prior cache entry");
        const auto invalid = open_yaml_source("id: [\n");
        require(!invalid.accepted && !open_yaml_source("id: [\n").accepted &&
                    decoded.results.size() == 3,
                "Invalid source diagnostics are cached without admitting the source");
        noveltea::authoring::YamlDecodeCache nested;
        {
            noveltea::authoring::ScopedYamlDecodeCache nested_scope(nested);
            require(open_yaml_source(room).accepted && nested.results.size() == 1,
                    "Nested Project session keeps an independent decode cache");
        }
        require(open_yaml_source(room).accepted && decoded.results.size() == 3,
                "Nested decode scope restores the enclosing Project cache");
    }
    require(opened.source == room, "open/validate leaves physical source unchanged");
    require(opened.source_json.find("\"destination\":\"corridor\"") != std::string::npos,
            "nested list entry is decoded");
    bool found = false;
    for (const auto& loc : opened.locations)
        if (loc.path == "/data/exits/0/destination") {
            found = true;
            require(loc.line == 8 && loc.column == 20, "nested source location");
        }
    require(found, "nested source provenance exists");
    for (const auto& loc : opened.locations)
        require(loc.path != "/data/background", "sparse omission not fabricated as null");

    auto keep = edit_yaml_source(room, {{"/data/exits/0/destination", "\"foyer\""}});
    if (!keep.accepted)
        std::cerr << "Keep error: " << keep.error << '\n';
    require(keep.accepted, "native Room field edit reopens");
    require(keep.source.find("destination: foyer # route note") != std::string::npos,
            "Keep preserves inline comment and original plain style");
    require(keep.source.find("# Room author notes") == 0 &&
                keep.source.find("    - id: hatch\n      destination: basement") !=
                    std::string::npos,
            "untouched source bytes and sibling list entry preserved");

    auto remove = edit_yaml_source(
        room, {{"/data/exits/0/destination", "\"foyer\"", YamlCommentDisposition::Remove}});
    if (!remove.accepted)
        std::cerr << "Remove error: " << remove.error << '\n';
    require(remove.accepted, "Remove result reopens");
    require(remove.source.find("destination: foyer # route note") == std::string::npos &&
                remove.source.find("destination: foyer") != std::string::npos,
            "Remove drops affected annotation");
    require(remove.source.find("# Room author notes") == 0 &&
                remove.source.find("contain # explicit default") != std::string::npos,
            "Remove retains unrelated and commented default annotations");

    auto same = edit_yaml_source(room, {{"/data/exits/0/destination", "\"corridor\""}});
    if (!same.accepted)
        std::cerr << "Same error: " << same.error << '\n';
    require(same.accepted && same.source == room, "no-op edit preserves exact source bytes");
    auto failed = edit_yaml_source(room, {{"/data/exits/0/destination", "\"foyer\""},
                                          {"/data/exits/0/destination/no-such-field", "42"}});
    require(!failed.accepted && failed.source == room, "invalid batch fails atomically");

    const auto added = edit_yaml_source(room, {{"/data/optionalNote", "\"yes\""}});
    require(added.accepted && added.source.find("  optionalNote: \"yes\"\n") != std::string::npos,
            "an omitted scalar may be explicitly authored with safe quoting");
    require(added.source.find("# Room author notes") == 0 &&
                added.source.find("destination: corridor # route note") != std::string::npos,
            "new sparse field leaves unrelated source and comments untouched");
    const auto omitted = edit_yaml_source(
        room, {{"/data/description", "\"\"", YamlCommentDisposition::Keep, "\"\""}});
    require(omitted.accepted && omitted.source.find("  description:") == std::string::npos,
            "changing an unannotated value to its declared default omits the key");
    const std::string empty_mappings =
        "chapters:\n  records: {}\n  assignments: {}\ntags:\n  records: {}\n";
    const auto first_empty = edit_yaml_source(
        empty_mappings, {{"/chapters/records", "{}", YamlCommentDisposition::Keep, "{}"}});
    require(first_empty.accepted, "removing one default-valued mapping preserves siblings");
    const auto last_empty =
        first_empty.accepted
            ? edit_yaml_source(first_empty.source, {{"/chapters/assignments", "{}",
                                                     YamlCommentDisposition::Keep, "{}"}})
            : first_empty;
    require(last_empty.accepted && last_empty.source.find("chapters: {}\n") == 0 &&
                last_empty.source.find("assignments:") == std::string::npos &&
                last_empty.source.find("tags:\n  records: {}\n") != std::string::npos,
            "omitting a final default child retains an explicit empty mapping, not YAML null");
    const auto annotated_owner =
        edit_yaml_source("chapters: # annotated owner\n  records: {}\n",
                         {{"/chapters/records", "{}", YamlCommentDisposition::Keep, "{}"}});
    require(!annotated_owner.accepted,
            "compaction fails closed rather than rewriting an annotated mapping owner");
    const auto keptDefault =
        edit_yaml_source(room, {{"/data/presentationSpace/edgePolicy", "\"cover\"",
                                 YamlCommentDisposition::Keep, "\"contain\""}});
    require(keptDefault.accepted &&
                keptDefault.source.find("edgePolicy: cover # explicit default") !=
                    std::string::npos,
            "Keep preserves comments on changed scalar with a declared default");
    const auto droppedDefault =
        edit_yaml_source(keptDefault.source, {{"/data/presentationSpace/edgePolicy", "\"contain\"",
                                               YamlCommentDisposition::Remove, "\"contain\""}});
    require(droppedDefault.accepted &&
                droppedDefault.source.find("edgePolicy:") == std::string::npos,
            "Remove can omit a commented field on return to its sparse default");
    const auto retainedDefault =
        edit_yaml_source(keptDefault.source, {{"/data/presentationSpace/edgePolicy", "\"contain\"",
                                               YamlCommentDisposition::Keep, "\"contain\""}});
    require(retainedDefault.accepted &&
                retainedDefault.source.find("edgePolicy: contain # explicit default") !=
                    std::string::npos,
            "Keep retains an explicit commented default on a semantic change");
    const auto untouchedDefault = edit_yaml_source(
        room, {{"/data/missingDefault", "null", YamlCommentDisposition::Keep, "null"}});
    require(untouchedDefault.accepted && untouchedDefault.source == room,
            "omitted default does not introduce a new key");
    const std::string sequence = "items:\n"
                                 "  - optional: changed\n"
                                 "    required: retained\n"
                                 "  - required: second\n";
    const auto sequenceOmission = edit_yaml_source(
        sequence, {{"/items/0/optional", "\"\"", YamlCommentDisposition::Remove, "\"\""}});
    require(sequenceOmission.accepted &&
                sequenceOmission.source_json ==
                    R"({"items":[{"required":"retained"},{"required":"second"}]})" &&
                sequenceOmission.source.find("  -\n    required: retained") != std::string::npos,
            "omitting a sequence mapping's first key preserves the sequence and sibling values");
    const auto emptyItem =
        edit_yaml_source("items:\n  - optional: changed\n",
                         {{"/items/0/optional", "\"\"", YamlCommentDisposition::Remove, "\"\""}});
    require(emptyItem.accepted && emptyItem.source_json == R"({"items":[{}]})" &&
                emptyItem.source.find("- {}") != std::string::npos,
            "omitting a sequence mapping's only key leaves an empty mapping item");
    const std::string header = "# document header\nid: old\ndata: {}\n";
    const auto headerRemove =
        edit_yaml_source(header, {{"/id", "\"new\"", YamlCommentDisposition::Remove}});
    require(headerRemove.accepted && headerRemove.source.find("# document header\n") == 0 &&
                headerRemove.source.find("id: new\n") != std::string::npos,
            "Remove on first root key preserves the document header");
    const auto headerOmission =
        edit_yaml_source("# document header\noptional: changed\ndata: {}\n",
                         {{"/optional", "\"\"", YamlCommentDisposition::Remove, "\"\""}});
    require(headerOmission.accepted && headerOmission.source == "# document header\ndata: {}\n",
            "default omission of first root key preserves the document header");
    const auto commentOmission =
        edit_yaml_source("data:\n  # field note\n  description: Changed\n  other: retained\n",
                         {{"/data/description", "\"\"", YamlCommentDisposition::Remove, "\"\""}});
    require(commentOmission.accepted && commentOmission.source == "data:\n  other: retained\n" &&
                commentOmission.source_json == R"({"data":{"other":"retained"}})",
            "default omission removes owned preceding field comment instead of reassigning it");
    const auto stringTags = open_yaml_source(
        "number: !!str 123\nboolean: !!str false\nempty: !!str null\n!!str 123: typed key\n");
    require(stringTags.accepted &&
                stringTags.source_json ==
                    R"({"number":"123","boolean":"false","empty":"null","123":"typed key"})",
            "explicit !!str disables implicit scalar typing for values and mapping keys");
    const std::string generated_flow =
        "editor: # parent annotation retained\n"
        "  recordMetadata: {\"rooms\":{\"first\":{\"tags\":[],\"color\":null}}}\n"
        "other: {untouched: 2} # untouched annotation\n";
    const std::string identity_source = "other: {untouched: 2} # untouched annotation\n"
                                        "structuredMessageIds: {}\n";
    const auto identity_edit = edit_yaml_source(
        identity_source,
        {{"/structuredMessageIds", R"({"/stages/canvas/text":"id"})", YamlCommentDisposition::Keep,
          std::nullopt, YamlEditOperation::Replace, true}});
    require(
        identity_edit.accepted &&
            identity_edit.source.starts_with("other: {untouched: 2} # untouched annotation\n") &&
            identity_edit.source.ends_with("structuredMessageIds: {\n"
                                           "    \"/stages/canvas/text\": \"id\"\n  }\n"),
        "canonical root flow replacement retains unrelated bytes");
    const auto flow_added = edit_yaml_source(
        generated_flow, {{"/editor/recordMetadata/rooms/second", R"({"tags":[],"color":null})"}});
    const std::string expression_source =
        "model:\n  asset: humanoid\n  expressionWeights: {happy: 0.7}\n  clips: []\n";
    YamlValueEdit remove_happy{"/model/expressionWeights/happy", ""};
    remove_happy.operation = YamlEditOperation::Remove;
    const auto expression_changed =
        edit_yaml_source(expression_source, {remove_happy,
                                             {"/model/expressionWeights/angry", "0.1"},
                                             {"/model/expressionWeights/surprised", "0.9"}});
    require(expression_changed.accepted,
            "VRM expression flow mapping removal and insertion: " + expression_changed.error);
    const auto expression_and_rotation =
        edit_yaml_source("data:\n  nodes:\n    - id: camera\n    - id: fill\n    - id: key\n"
                         "    - id: constraint-twist\n      transform: {rotationDeg: [0, 15, 0]}\n"
                         "      model:\n        asset: humanoid\n"
                         "        expressionWeights: {happy: 0.7}\n        clips: []\n",
                         {{"/data/nodes/3/transform/rotationDeg/1", "12.71338939666748"},
                          {"/data/nodes/3/model/expressionWeights/happy", "",
                           YamlCommentDisposition::Keep, std::nullopt, YamlEditOperation::Remove},
                          {"/data/nodes/3/model/expressionWeights/angry", "0.1"},
                          {"/data/nodes/3/model/expressionWeights/surprised", "0.9"}});
    require(expression_and_rotation.accepted,
            "VRM Stage dirty checkpoint YAML projection: " + expression_and_rotation.error);
    if (expression_and_rotation.accepted) {
        const auto& projected = expression_and_rotation.source_json;
        require(projected.find("\"happy\"") == std::string::npos &&
                    projected.find("\"angry\":0.1") != std::string::npos &&
                    projected.find("\"surprised\":0.9") != std::string::npos,
                "VRM Stage projection retains exact expression weights");
    }
    if (expression_and_rotation.accepted) {
        const auto actual = jsoncons::json::parse(expression_and_rotation.source_json);
        const auto& model = actual.at("data").at("nodes").at(3).at("model");
        require(model.at("expressionWeights").size() == 2 &&
                    model.at("expressionWeights").contains("angry") &&
                    model.at("expressionWeights").contains("surprised"),
                "VRM Stage projected YAML retains the two new expression weights");
    }
    {
        const std::string source =
            "id: lab-humanoid-models\nlabel: Shared humanoid animation\ndata:\n"
            "  space: world-3d\n  toneMapping: none\n  nodes:\n"
            "    - id: camera\n      transform: {position: [0, 0.85, 5]}\n"
            "      camera: {projection: orthographic-3d, verticalSize: 2.25, near: 0.1, far: 100}\n"
            "    - id: fill\n"
            "      light: {kind: hemisphere, skyColor: \"#ffffff\", groundColor: \"#b0b0b0\", "
            "intensity: 0.35}\n"
            "    - id: key\n      transform: {rotationDeg: [-20, -30, 0]}\n"
            "      light: {kind: directional, color: \"#ffffff\", intensity: 0.65}\n"
            "    - id: constraint-twist\n"
            "      transform: {position: [-0.9, 0, 0], rotationDeg: [0, 15, 0]}\n"
            "      model:\n        asset: lab-constraint-twist\n"
            "        expressionWeights: {happy: 0.7}\n"
            "        ik:\n          - binding: {limb: leftArm}\n"
            "            target: {kind: worldPoint, position: [-0.55, 1.2, 0.35]}\n"
            "            poleVector: [0, 0, 1]\n"
            "        clips:\n"
            "          - {clip: Idle_Talking_Loop, clipAsset: lab-idle-talking, loopMode: loop, "
            "clock: gameplay}\n"
            "    - id: seed-san\n"
            "      transform: {position: [0.9, 0, 0], rotationDeg: [0, -15, 0]}\n"
            "      model:\n        asset: lab-seed-san\n"
            "        gaze: {kind: worldPoint, position: [0, 1.4, 4]}\n"
            "        clips:\n"
            "          - {clip: Idle_Talking_Loop, clipAsset: lab-idle-talking, loopMode: loop, "
            "clock: ambient}\n"
            "  outputs:\n    - camera: {compositionInstances: [], terminal: [camera]}\n"
            "      target: {kind: viewport}\n";
        const auto before = open_yaml_source(source);
        const auto result = edit_yaml_source(
            source,
            expression_and_rotation.accepted
                ? std::vector<YamlValueEdit>{{"/data/nodes/3/transform/rotationDeg/1",
                                              "12.71338939666748"},
                                             {"/data/nodes/3/model/expressionWeights/happy", "",
                                              YamlCommentDisposition::Keep, std::nullopt,
                                              YamlEditOperation::Remove},
                                             {"/data/nodes/3/model/expressionWeights/angry", "0.1"},
                                             {"/data/nodes/3/model/expressionWeights/surprised",
                                              "0.9"}}
                : std::vector<YamlValueEdit>{});
        auto expected = jsoncons::json::parse(before.source_json);
        auto& node = expected["data"]["nodes"][3];
        node["transform"]["rotationDeg"][1] = 12.71338939666748;
        node["model"]["expressionWeights"].erase("happy");
        node["model"]["expressionWeights"]["angry"] = 0.1;
        node["model"]["expressionWeights"]["surprised"] = 0.9;
        require(result.accepted && jsoncons::json::parse(result.source_json) == expected,
                "Complete humanoid Stage YAML projection preserves working JSON");
    }
    require(flow_added.accepted &&
                flow_added.source.find(R"("first":{"tags":[],"color":null})") !=
                    std::string::npos &&
                flow_added.source.find("other: {untouched: 2} # untouched annotation") !=
                    std::string::npos,
            "insert into an unannotated flow mapping retains prior fields and unrelated comments");
    if (flow_added.accepted) {
        YamlValueEdit delete_second{"/editor/recordMetadata/rooms/second", ""};
        delete_second.operation = YamlEditOperation::Remove;
        const auto flow_removed = edit_yaml_source(flow_added.source, {delete_second});
        require(flow_removed.accepted && flow_removed.source == generated_flow,
                "delete from a generated flow mapping restores exact prior bytes");
    }
    const auto flow_default = edit_yaml_source(
        "data: {\"first\":\"keep\",\"second\":\"changed\"}\n",
        {{"/data/second", R"("default")", YamlCommentDisposition::Keep, R"("default")"}});
    require(flow_default.accepted && flow_default.source == "data: {\"first\":\"keep\"}\n",
            "sparse-default omission from a plain flow mapping preserves peer spelling");
    YamlValueEdit remove_first{"/data/first", ""};
    remove_first.operation = YamlEditOperation::Remove;
    const auto first_flow_removed = edit_yaml_source(
        "data: { first: [1,2], last: \"keep\" }\nother: 1 # retained\n", {remove_first});
    require(first_flow_removed.accepted &&
                first_flow_removed.source_json == R"({"data":{"last":"keep"},"other":1})" &&
                first_flow_removed.source.find("last: \"keep\"") != std::string::npos &&
                first_flow_removed.source.find("other: 1 # retained") != std::string::npos,
            "removing the first flow entry preserves following peer spelling and comments");
    YamlValueEdit remove_inline{"/data/stages/0/inline", ""};
    remove_inline.operation = YamlEditOperation::Remove;
    const std::string inline_mount =
        "data:\n  stages:\n    - inline:\n        nodes:\n          - id: backdrop\n"
        "            visualColor: \"#ffffff\"\n      slotId: foreground\n"
        "  label: Retained # unrelated note\n";
    const auto extracted = edit_yaml_source(inline_mount, {remove_inline});
    require(extracted.accepted &&
                extracted.source_json ==
                    R"({"data":{"stages":[{"slotId":"foreground"}],"label":"Retained"}})" &&
                extracted.source.find("  label: Retained # unrelated note") != std::string::npos,
            "removing an unannotated inline block preserves its mount and following siblings");
    auto annotated_inline = inline_mount;
    annotated_inline.replace(annotated_inline.find("id: backdrop"), 12,
                             "id: backdrop # owned note");
    require(!edit_yaml_source(annotated_inline, {remove_inline}).accepted,
            "removing an annotated inline block requires comment disposition");
    YamlValueEdit append_zoom{"/camera/zoom", "1.5"};
    append_zoom.operation = YamlEditOperation::Add;
    const auto zoom = edit_yaml_source(
        "camera:\n  referenceSize: [1920, 1080]\n  containment: {x: 0, 'y': 0}\nnext: retained\n",
        {append_zoom});
    require(
        zoom.accepted &&
            zoom.source_json ==
                R"({"camera":{"referenceSize":[1920,1080],"containment":{"x":0,"y":0},"zoom":1.5},"next":"retained"})",
        "appending an optional camera field after a flow container preserves ordered source "
        "identity");
    const std::string narrative_sequence = "events:\n"
                                           "  # Author's first Event\n"
                                           "  - id: first\n"
                                           "    label: first # explicit default\n"
                                           "  - id: last\n"
                                           "    label: Last\n"
                                           "terminal: done # untouched\n";
    YamlValueEdit insert_event{"/events/0", R"({"id":"new"})"};
    insert_event.operation = YamlEditOperation::Add;
    const auto inserted = edit_yaml_source(narrative_sequence, {insert_event});
    require(
        inserted.accepted &&
            inserted.source_json ==
                R"({"events":[{"id":"new"},{"id":"first","label":"first"},{"id":"last","label":"Last"}],"terminal":"done"})" &&
            inserted.source.find("  # Author's first Event\n  - id: first\n"
                                 "    label: first # explicit default\n") != std::string::npos &&
            inserted.source.ends_with("terminal: done # untouched\n"),
        "inserting a sparse Event preserves the existing annotated Event and sibling source");
    if (inserted.accepted) {
        YamlValueEdit remove_event{"/events/0", ""};
        remove_event.operation = YamlEditOperation::Remove;
        const auto restored = edit_yaml_source(inserted.source, {remove_event});
        require(restored.accepted && restored.source == narrative_sequence,
                "removing an inserted Event restores the original annotated source");
    }
    YamlValueEdit remove_only{"/data/only", ""};
    remove_only.operation = YamlEditOperation::Remove;
    const auto empty_flow =
        edit_yaml_source("data: {\"only\":{\"nested\":[1,2]}}\n", {remove_only});
    require(empty_flow.accepted && empty_flow.source == "data: {}\n",
            "removing the only flow entry leaves an empty mapping");
    const auto multiline_flow =
        edit_yaml_source("data: {\n  a: 1,\n  b: 2\n}\n", {{"/data/c", "3"}});
    require(!multiline_flow.accepted,
            "complex multiline flow mappings remain behind a conservative writer guard");
    const std::string flow = "data: {a: 1, b: 2} # authored flow\n";
    for (const auto& edit : {
             YamlValueEdit{"/data/c", "3"},
             YamlValueEdit{"/data/a", "0", YamlCommentDisposition::Keep, "0"},
         }) {
        const auto result = edit_yaml_source(flow, {edit});
        require(!result.accepted && result.source == flow,
                "unsafe flow-mapping insertion and omission fail without collateral rewrites");
    }

    const std::vector<std::string> invalid{
        "id: a\nid: b\n",
        "a: yes\n",
        "a: 01\n",
        "a: +12\n",
        "a: .nan\n",
        "a: .inf\n",
        "a: 0x12\n",
        "a: [1, 2\n",
        "a: &anchor name\nb: *anchor\n",
        "a: !local v\n",
        "a: 1\n---\nb: 2\n",
        "a: {b: 1, b: 2}\n",
        "? [one, two]\n: thing\n",
        "a: 1\n%YAML 1.1\n---\nb: 2\n",
    };
    for (const auto& text : invalid)
        require(!open_yaml_source(text).accepted,
                "reject restricted-profile invalid YAML: " + text);
    for (const auto& text : {
             std::string("value: ") + char(0xff) + "\n",
             std::string("value: ") + "\xed\xa0\x80" + "\n",
             std::string("value: ") + "\xf0\x80\x80\x80" + "\n",
             std::string("value: \0after\n", 14),
         })
        require(!open_yaml_source(text).accepted, "reject non-UTF-8 or NUL YAML source");
    for (const auto& text : {"a: true\n", "a: null\n", "a: 2.5e+3\n", "a: \"yes\"\n", "a: '01'\n",
                             "a: [true, null, 4]\n"})
        require(open_yaml_source(text).accepted, "accept canonical scalar: " + std::string(text));

    return failures ? 1 : 0;
}
