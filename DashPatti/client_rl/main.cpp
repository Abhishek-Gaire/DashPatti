#include <cstdio>

#include "app.hpp"

int main(int argc, char** argv) {
    // line buffered so that the --verbose log is readable while running
    setvbuf(stdout, nullptr, _IOLBF, 0);
    dash::App app;
    if (!app.init(argc, argv)) return 1;
    app.run();
    app.shutdown();
    return 0;
}
