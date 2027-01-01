#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include "b3port/user_dir.h"
#include "b3settings/device_profile.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

extern int b3native_play_main(int argc, char** argv);

namespace {

std::string ios_documents_dir() {
    @autoreleasepool {
        NSArray<NSString*>* paths = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
        if (paths.count > 0) return std::string([paths[0] UTF8String]);
    }
    return {};
}

void prepare_ios_env() {
    setenv("B3_VU0_AOT", "1", 0);
    setenv("B3_SPU2_SPLIT", "1", 0);
    setenv("B3_CAR_ENV", "sky", 0);
    const std::string docs = ios_documents_dir();
    if (!docs.empty()) {
        const std::filesystem::path user_dir = std::filesystem::path(docs) / "b3port" / "native";
        std::error_code ec;
        std::filesystem::create_directories(user_dir, ec);
        setenv("B3PORT_USER_DIR", user_dir.string().c_str(), 0);
    }
    b3settings::ensure_device_profile_settings("apple-mobile");
}

}

int SDL_main(int argc, char** argv) {
    @autoreleasepool {
        dispatch_async(dispatch_get_main_queue(), ^{
            [UIApplication sharedApplication].idleTimerDisabled = YES;
        });
    }
    prepare_ios_env();
    for (;;) {
        const int rc = b3native_play_main(argc, argv);
        if (rc != 120) return rc;
    }
}
