#import <Foundation/Foundation.h>

typedef struct {
    BOOL mcp;
    BOOL updates;
} SetupOptions;

static SetupOptions setupOptionsForHome(NSString *home) {
    NSFileManager *files = NSFileManager.defaultManager;
    NSString *library = [home stringByAppendingPathComponent:@"Library"];
    // The relay and AU remain installed even when both optional features are off.
    BOOL installed = [files fileExistsAtPath:[home stringByAppendingPathComponent:@"Applications/OpenUtau Alt.app"]] ||
        [files fileExistsAtPath:[library stringByAppendingPathComponent:@"LaunchAgents/moe.kakaru.openutau-bridge-relay.plist"]] ||
        [files fileExistsAtPath:[library stringByAppendingPathComponent:@"Audio/Plug-Ins/Components/OpenUtau Bridge.component"]];
    return (SetupOptions){
        .mcp = [files fileExistsAtPath:[library stringByAppendingPathComponent:@"OpenUtau/Plugins/OpenUtau.Plugin.McpBridge.dll"]],
        .updates = !installed || [files fileExistsAtPath:[library stringByAppendingPathComponent:@"LaunchAgents/moe.kakaru.openutau-au-update.plist"]]
    };
}
