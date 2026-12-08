# Publisher Metadata
set(SUNSHINE_PUBLISHER_NAME "Dey410"
        CACHE STRING "The name of the publisher (not developer) of the application.")
set(SUNSHINE_PUBLISHER_WEBSITE "https://github.com/Dey410/SunshineEnhancedforMac"
        CACHE STRING "The URL of the publisher's website.")
set(SUNSHINE_PUBLISHER_ISSUE_URL "https://github.com/Dey410/SunshineEnhancedforMac/issues"
        CACHE STRING "The URL of the publisher's support site or issue tracker.")

option(BUILD_DOCS "Build API documentation" OFF)
option(BUILD_TESTS "Build unit tests." ON)
option(BUILD_WERROR "Enable -Werror flag." OFF)

option(SUNSHINE_ENABLE_TRAY "Enable system tray icon." ON)
option(BOOST_USE_STATIC "Use static boost libraries." OFF)
