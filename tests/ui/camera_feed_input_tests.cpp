#include "runtime_ui_lifecycle_fixture.hpp"

#include "ui/rmlui/runtime_ui_facade_access.hpp"

#include <SDL3/SDL_events.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

namespace {

using namespace noveltea;
using Access = ui::rmlui::RuntimeUiFacadeAccess;
using Reason = CameraFeedInputReason;

core::StageSurfaceEndpoint endpoint(const char* surface)
{
    return {{core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
             core::StageMountSlotId::create("evidence").value()},
            core::RenderSurfaceId::create(surface).value()};
}

// A 400x300 game with one Layout. Every feed shows a 100x50 producer image.
class FeedDesk {
public:
    explicit FeedDesk(const std::string& body, bool consent = true)
    {
        REQUIRE(fixture.initialize());
        const auto metrics = make_presentation_metrics(
            make_host_surface_metrics(400, 300, 400, 300), {.reference = {.size = {400, 300}}});
        REQUIRE(metrics);
        ui().resize(metrics.value());
        ui().set_camera_feed_input_admission(
            [this](const RuntimeUI::CameraFeedProducerIdentity&) { return admission; });
        mount("desk", body, consent, 1);
    }

    void mount(const std::string& id, const std::string& body, bool consent, std::uint32_t order)
    {
        core::MountedLayoutPolicy policy;
        policy.plane = core::PresentationPlane::GameUi;
        policy.input = core::LayoutInputMode::Normal;
        policy.local_order = static_cast<std::int32_t>(order);
        REQUIRE(ui().load_document_from_memory_for_layout(
            id,
            "<rml><head><style>body { width: 400px; height: 300px; margin: 0; }"
            "nt-camera-feed, button, div { display: block; position: absolute; margin: 0; "
            "padding: 0; border-width: 0; width: 200px; height: 100px; }"
            "button { tab-index: auto; }</style></head><body>" +
                body + "</body></rml>",
            "preview://" + id + ".rml", true, policy, order));
        RuntimeUiLayoutMountContext context{
            core::SessionPresentationOwner{core::PresentationSessionId::from_number(1)},
            core::ScopedLayoutMountKey{core::ScopedLayoutInstanceId::create(id).value()},
            core::LayoutMountOccurrenceId::from_number(order)};
        context.allow_camera_feeds = true;
        context.declared_feed_ports = {{"left", consent}, {"right", consent}};
        ui().set_layout_mount_context(id, std::move(context));
        for (const char* port : {"left", "right"})
            connect(id, port);
        ui().begin_frame({});
        ui().end_frame(); // Resolves transforms.
    }

    void connect(const std::string& id, const char* port)
    {
        Access::connect_camera_feed(ui(), id, port, {100, 50},
                                    {std::nullopt, endpoint(port).stage,
                                     core::StageOccurrenceId::from_number(1),
                                     endpoint(port).surface});
    }

    RuntimeUI& ui() { return fixture.runtime_ui(); }

    RuntimeUiEventResult move(float x, float y)
    {
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.x = x;
        event.motion.y = y;
        return ui().process_event(event);
    }
    RuntimeUiEventResult button(float x, float y, bool down, std::uint8_t which = SDL_BUTTON_LEFT)
    {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.x = x;
        event.button.y = y;
        event.button.button = which;
        event.button.down = down;
        event.button.clicks = 1;
        return ui().process_event(event);
    }
    RuntimeUiEventResult key(SDL_Keycode code, bool down = true)
    {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        event.key.key = code;
        event.key.down = down;
        return ui().process_event(event);
    }

    noveltea::test::RuntimeUiLifecycleFixture fixture;
    Reason admission = Reason::Admitted;
};

// "surface x,y", "surface x,y outside", "taken", or the reason a feed stayed a picture.
std::string describe(const RuntimeUiEventResult& result)
{
    if (!result.camera_feed)
        return "none";
    const auto& feed = *result.camera_feed;
    if (feed.producer) {
        const auto number = [](float value) { return std::to_string(std::lround(value)); };
        return feed.producer->surface.text() + " " + number(feed.pixel.x) + "," +
               number(feed.pixel.y) + (feed.inside ? "" : " outside");
    }
    return feed.taken ? "taken" : std::string(camera_feed_input_reason_name(feed.reason));
}

constexpr const char* two_feeds =
    "<nt-camera-feed id='a' port='left' fit='stretch' style='left: 0px; top: 0px'/>"
    "<nt-camera-feed id='b' port='right' fit='stretch' crop-x='0.5' crop-width='0.5' "
    "style='left: 200px; top: 0px'/>"
    "<button id='overlay' style='left: 150px; top: 50px; width: 50px; height: 50px'>X</button>";

} // namespace

TEST_CASE("Camera feed points round-trip through fit, crop, flips, transforms and clips",
          "[ui][camera_feed]")
{
    struct Case {
        const char* name;
        std::string body;
        Vec2 point;
        std::string expected;
        bool exposed;
    };
    const auto feed = [](const std::string& attributes, const std::string& style) {
        return "<nt-camera-feed port='left' " + attributes + " style='" + style + "'/>";
    };
    const Case cases[] = {
        {"stretch",
         feed("fit='stretch'", "left:0px;top:0px;height:200px"),
         {50, 100},
         "left 25,25",
         true},
        {"contain", feed("", "left:0px;top:0px;height:200px"), {50, 100}, "left 25,25", true},
        {"contain bar", feed("", "left:0px;top:0px;height:200px"), {50, 20}, "outside-image", true},
        {"cover crops the sides",
         feed("fit='cover'", "left:0px;top:0px;height:200px"),
         {1, 100},
         "left 25,25",
         true},
        {"crop and both flips",
         feed("fit='stretch' crop-x='0.5' crop-width='0.5' flip-x='true' flip-y='true'",
              "left:0px;top:0px"),
         {20, 10},
         "left 95,45",
         false},
        {"padding is not image",
         feed("fit='stretch'", "left:0px;top:0px;padding:20px"),
         {10, 50},
         "outside-image",
         true},
        {"scaled and rotated",
         feed("fit='stretch'",
              "left:100px;top:100px;transform:rotate(90deg);transform-origin:50% 50%"),
         {200, 100},
         "left 25,25",
         true},
        {"perspective",
         feed("fit='stretch'", "left:0px;top:0px;transform:perspective(200px) rotateY(40deg)"),
         {100, 50},
         "invalid-transform",
         false},
        {"clipped by its parent",
         "<div style='left:0px;top:0px;width:40px;height:40px;overflow:hidden'>" +
             feed("fit='stretch'", "position:static") + "</div>",
         {60, 20},
         "none",
         false},
        {"masked by its parent",
         "<div style='left:0px;top:0px;mask-image:horizontal-gradient(#ffff #fff0)'>" +
             feed("fit='stretch'", "left:0px;top:0px") + "</div>",
         {60, 20},
         "masked",
         false},
        {"rounded clip",
         "<div style='left:0px;top:0px;overflow:hidden;border-radius:40px'>" +
             feed("fit='stretch'", "left:0px;top:0px") + "</div>",
         {3, 3},
         "outside-image",
         true},
    };
    for (const auto& item : cases) {
        DYNAMIC_SECTION(item.name)
        {
            FeedDesk desk(item.body);
            const auto moved = desk.move(item.point.x, item.point.y);
            CHECK(describe(moved) == item.expected);
            // (25, 25) is the pixel that most of these displays show.
            CHECK(desk.ui().camera_feed_exposes(endpoint("left"), {25, 25}) == item.exposed);
            if (moved.camera_feed && moved.camera_feed->producer)
                CHECK(desk.ui().camera_feed_exposes(endpoint("left"), moved.camera_feed->pixel));
        }
    }
}

TEST_CASE("Camera feeds compete by paint order and need every consent", "[ui][camera_feed]")
{
    FeedDesk desk(two_feeds);
    CHECK(describe(desk.move(50, 50)) == "left 25,25");
    CHECK(describe(desk.move(300, 50)) == "right 75,25");
    CHECK(desk.ui().take_camera_feed_exit());
    CHECK_FALSE(desk.ui().take_camera_feed_exit());

    // The button over the left feed wins, for real pointers and for a reticle alike.
    CHECK(describe(desk.move(175, 75)) == "none");
    CHECK(desk.ui().take_camera_feed_exit());
    CHECK(describe(desk.button(175, 75, true)) == "none");
    (void)desk.button(175, 75, false);
    CHECK_FALSE(desk.ui().focused_camera_feed());
    CHECK(desk.ui().camera_feed_exposes(endpoint("left"), {25, 25}));
    CHECK_FALSE(desk.ui().camera_feed_exposes(endpoint("left"), {87, 37}));
    CHECK_FALSE(desk.ui().camera_feed_exposes(endpoint("right"), {25, 25}));
    CHECK(desk.ui().camera_feed_exposes(endpoint("right"), {75, 25}));

    desk.admission = Reason::ProducerDisplayOnly;
    CHECK(describe(desk.move(50, 50)) == "producer-display-only");
    desk.admission = Reason::Blocked;
    CHECK(describe(desk.move(50, 50)) == "blocked");
    CHECK_FALSE(desk.ui().camera_feed_exposes(endpoint("left"), {25, 25}));
    CHECK(describe(desk.button(50, 50, true)) == "blocked");
    (void)desk.button(50, 50, false);
    CHECK_FALSE(desk.ui().focused_camera_feed());

    // Another Layout on top hides the displays below it.
    desk.admission = Reason::Admitted;
    desk.mount("cover", "<button style='left:0px;top:0px'>C</button>", true, 2);
    CHECK(describe(desk.move(50, 50)) == "none");
    CHECK_FALSE(desk.ui().camera_feed_exposes(endpoint("left"), {25, 25}));
}

TEST_CASE("A feed port without consent stays a picture", "[ui][camera_feed]")
{
    FeedDesk desk(two_feeds, false);
    CHECK(describe(desk.move(50, 50)) == "consumer-display-only");
    CHECK_FALSE(desk.ui().camera_feed_exposes(endpoint("left"), {25, 25}));
    (void)desk.button(50, 50, true);
    desk.ui().reconcile_camera_feed_input();
    CHECK_FALSE(desk.ui().focused_camera_feed());
}

TEST_CASE("A captured feed press keeps its display until release or cancellation",
          "[ui][camera_feed]")
{
    FeedDesk desk(two_feeds);
    CHECK(describe(desk.button(50, 50, true)) == "left 25,25");
    desk.ui().hold_camera_feed_press(true);
    REQUIRE(desk.ui().camera_feed_capture_pointer() == 0);

    SECTION("moves and releases outside, over another display")
    {
        CHECK(describe(desk.move(300, 150)) == "left 150,75 outside");
        // Other buttons and contacts cannot join or end the gesture.
        CHECK(describe(desk.button(300, 50, true, SDL_BUTTON_RIGHT)) == "taken");
        CHECK(describe(desk.button(300, 50, false, SDL_BUTTON_RIGHT)) == "taken");
        CHECK_FALSE(desk.ui().camera_feed_exposes(endpoint("right"), {75, 25}));
        CHECK(describe(desk.button(300, 150, false)) == "left 150,75 outside");
        CHECK_FALSE(desk.ui().camera_feed_capture_pointer());
        CHECK_FALSE(desk.ui().take_camera_feed_exit());
        CHECK(describe(desk.move(300, 50)) == "right 75,25");
    }
    SECTION("Escape cancels first, drains the release, then leaves the display")
    {
        CHECK(desk.key(SDLK_ESCAPE).panel_consumed_key);
        CHECK(desk.ui().take_camera_feed_exit());
        CHECK_FALSE(desk.ui().camera_feed_capture_pointer());
        CHECK(desk.ui().focused_camera_feed());
        CHECK(describe(desk.button(50, 50, false)) == "taken");
        CHECK(desk.key(SDLK_ESCAPE).panel_consumed_key);
        CHECK_FALSE(desk.ui().focused_camera_feed());
        CHECK_FALSE(desk.key(SDLK_ESCAPE).camera_feed_key);
    }
    SECTION("a replaced producer or withdrawn admission cancels and drains")
    {
        SECTION("producer")
        {
            Access::connect_camera_feed(desk.ui(), "desk", "left", {100, 50},
                                        {std::nullopt, endpoint("left").stage,
                                         core::StageOccurrenceId::from_number(2),
                                         endpoint("left").surface});
        }
        SECTION("admission") { desk.admission = Reason::Blocked; }
        SECTION("document") { REQUIRE(desk.ui().unload_document("desk")); }
        desk.ui().reconcile_camera_feed_input();
        CHECK(desk.ui().take_camera_feed_exit());
        CHECK_FALSE(desk.ui().camera_feed_capture_pointer());
        desk.admission = Reason::Admitted;
        CHECK(describe(desk.button(50, 50, false)) == "taken");
        // The next press is an ordinary one again.
        CHECK(describe(desk.button(50, 50, false)) == "none");
    }
}

TEST_CASE("Camera feed focus is deliberate and owns keys until Tab or Escape", "[ui][camera_feed]")
{
    FeedDesk desk(two_feeds);
    (void)desk.move(50, 50);
    desk.ui().reconcile_camera_feed_input();
    CHECK_FALSE(desk.ui().focused_camera_feed());
    CHECK_FALSE(desk.key(SDLK_W).camera_feed_key);

    (void)desk.button(50, 50, true);
    (void)desk.button(50, 50, false);
    desk.ui().reconcile_camera_feed_input();
    REQUIRE(desk.ui().focused_camera_feed() == endpoint("left"));
    CHECK(desk.key(SDLK_W).camera_feed_key);
    CHECK(desk.key(SDLK_W, false).camera_feed_key);

    CHECK_FALSE(desk.key(SDLK_TAB).camera_feed_key);
    desk.ui().reconcile_camera_feed_input();
    REQUIRE(desk.ui().focused_camera_feed() == endpoint("right"));
    (void)desk.key(SDLK_TAB);
    desk.ui().reconcile_camera_feed_input();
    CHECK_FALSE(desk.ui().focused_camera_feed());
    CHECK_FALSE(desk.key(SDLK_W).camera_feed_key);

    (void)desk.button(50, 50, true);
    desk.ui().cancel_camera_feed_input(true);
    CHECK_FALSE(desk.ui().focused_camera_feed());
    CHECK(desk.ui().take_camera_feed_exit());
}
