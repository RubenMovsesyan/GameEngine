// The cooker: turns source assets into cooked ones. See src/apps/cooker/AGENTS.md.
//
//   ./run cooker [--root <dir>]

#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <apps/cooker/cooker.hpp>

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    app::Application<cooker::Cooker> app{{.width = 1600, .height = 900, .title = "Cooker"}, argc, argv};
    app.run();
    return 0;
}
