#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc == 3 && strcmp(argv[1], "--query") == 0) {
            NSURL *file = [NSURL fileURLWithPath:@(argv[2])];
            NSURL *handler = [[NSWorkspace sharedWorkspace] URLForApplicationToOpenURL:file];
            printf("%s\n", handler.path.UTF8String ?: "(none)");
            return 0;
        }
        if (argc != 2) { return 2; }
        NSURL *app = [NSURL fileURLWithPath:@(argv[1]) isDirectory:YES];
        NSBundle *bundle = [NSBundle bundleWithURL:app];
        NSString *identifier = bundle.bundleIdentifier;
        if (![identifier isEqualToString:@"io.github.sotwat.openutau-plus"] ||
            ![bundle.infoDictionary[@"CFBundleDisplayName"] isEqualToString:@"OpenUtau Alt"]) { return 3; }
        if (LSRegisterURL((__bridge CFURLRef)app, true) != noErr) { return 4; }
        int result = 0;
        for (NSString *extension in @[@"ust", @"ustx"]) {
            NSMutableSet *types = [NSMutableSet setWithObject:[@"moe.kakaru.openutau.logic-au" stringByAppendingFormat:@".%@", extension]];
            NSArray *registered = CFBridgingRelease(UTTypeCreateAllIdentifiersForTag(
                kUTTagClassFilenameExtension, (__bridge CFStringRef)extension, NULL));
            if (registered) { [types addObjectsFromArray:registered]; }
            for (NSString *type in types) {
                OSStatus status = LSSetDefaultRoleHandlerForContentType((__bridge CFStringRef)type,
                        kLSRolesAll, (__bridge CFStringRef)identifier);
                if (status != noErr) {
                    fprintf(stderr, "Finder %s: %d\n", type.UTF8String, (int)status);
                    result = 5;
                    continue;
                }
                NSString *actual = CFBridgingRelease(LSCopyDefaultRoleHandlerForContentType(
                    (__bridge CFStringRef)type, kLSRolesAll));
                if (![actual isEqualToString:identifier]) {
                    fprintf(stderr, "Finder %s: default not confirmed\n", type.UTF8String);
                    result = 6;
                }
            }

        }
        return result;
    }
}
