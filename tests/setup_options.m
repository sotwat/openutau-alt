#import "../distribution/setup_options.h"

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc != 4) return 2;
        SetupOptions options = setupOptionsForHome([NSString stringWithUTF8String:argv[1]]);
        printf("Setup defaults: MCP=%d updates=%d\n", options.mcp, options.updates);
        return options.mcp != atoi(argv[2]) || options.updates != atoi(argv[3]);
    }
}
