#include <SDL3/SDL_main.h>

#include "sandbox_app.hpp"
#include "tests/stage_image_witness.hpp"

#include <string_view>

// SDL_main.h renames this to SDL_main so SDL3 can find it on all platforms.
int main(int argc, char* argv[])
{
    if (argc == 2 && std::string_view(argv[1]) == "--stage-image-witness")
        return noveltea::sandbox::run_stage_image_witness();
    noveltea::App app;
    return app.run(argc, argv);
}
