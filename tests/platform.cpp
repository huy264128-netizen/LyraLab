#include <GenericDefines.hpp>

#include <climits>
#include <string_view>

static_assert(platform::isSupportedPlatform,
              "LyraLab must be built for a supported platform");
static_assert(platform::supportedPlatforms.size() == 3);
static_assert(platform::supportedPlatforms[0] == "windows");
static_assert(platform::supportedPlatforms[1] == "linux");
static_assert(platform::supportedPlatforms[2] == "android");
static_assert(static_cast<int>(platform::isWindows) +
                  static_cast<int>(platform::isLinux) +
                  static_cast<int>(platform::isAndroid) ==
              1);
static_assert(platform::pointerBits == sizeof(void *) * CHAR_BIT);

int main() {
  const std::string_view os{platform::os};
  if (platform::isWindows)
    return os == "windows" ? 0 : 1;
  if (platform::isLinux)
    return os == "linux" ? 0 : 1;
  if (platform::isAndroid)
    return os == "android" ? 0 : 1;
  return 2;
}
