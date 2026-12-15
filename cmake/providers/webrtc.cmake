option(LIBCHIAKING_LIBDATACHANNEL "Build the libdatachannel peer connection provider when it is found" ON)
if(LIBCHIAKING_LIBDATACHANNEL)
    find_path(LIBCHIAKING_LIBDATACHANNEL_INCLUDE_DIR rtc/rtc.hpp)
    find_library(LIBCHIAKING_LIBDATACHANNEL_LIBRARY NAMES datachannel)
    find_library(LIBCHIAKING_LIBJUICE_LIBRARY NAMES juice)
    find_library(LIBCHIAKING_LIBSRTP_LIBRARY NAMES srtp2)
    find_library(LIBCHIAKING_USRSCTP_LIBRARY NAMES usrsctp)
    find_package(OpenSSL QUIET COMPONENTS SSL Crypto)
    if(LIBCHIAKING_LIBDATACHANNEL_INCLUDE_DIR)
        include(CheckCXXSourceCompiles)
        set(CMAKE_REQUIRED_INCLUDES "${LIBCHIAKING_LIBDATACHANNEL_INCLUDE_DIR}")
        set(CMAKE_REQUIRED_DEFINITIONS -DRTC_STATIC)
        check_cxx_source_compiles([=[
#include <rtc/configuration.hpp>
int main () {
    rtc::Configuration configuration;
    configuration.allowSha1DtlsSignatures = true;
    return configuration.allowSha1DtlsSignatures ? 0 : 1;
}
]=] LIBCHIAKING_LIBDATACHANNEL_PATCHED)
        unset(CMAKE_REQUIRED_INCLUDES)
        unset(CMAKE_REQUIRED_DEFINITIONS)
        if(NOT LIBCHIAKING_LIBDATACHANNEL_PATCHED)
            message(STATUS "libchiaking libdatachannel peer connections need libdatachannel with the patches in "
                "lib/patches (rtc::Configuration::allowSha1DtlsSignatures); building without peer connections")
        endif()
    endif()
endif()
set(LIBCHIAKING_HAS_LIBDATACHANNEL 0)
if(LIBCHIAKING_LIBDATACHANNEL AND LIBCHIAKING_LIBDATACHANNEL_INCLUDE_DIR AND LIBCHIAKING_LIBDATACHANNEL_LIBRARY
        AND LIBCHIAKING_LIBDATACHANNEL_PATCHED
        AND LIBCHIAKING_LIBJUICE_LIBRARY AND LIBCHIAKING_LIBSRTP_LIBRARY AND LIBCHIAKING_USRSCTP_LIBRARY
        AND TARGET OpenSSL::SSL)
    find_package(Threads REQUIRED)
    add_library(libchiaking_webrtc STATIC src/platform/webrtc/libdatachannel.cpp)
    target_include_directories(libchiaking_webrtc
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_include_directories(libchiaking_webrtc SYSTEM PRIVATE "${LIBCHIAKING_LIBDATACHANNEL_INCLUDE_DIR}")
    target_compile_definitions(libchiaking_webrtc PRIVATE RTC_ENABLE_MEDIA=1 RTC_ENABLE_WEBSOCKET=0 RTC_STATIC)
    target_link_libraries(libchiaking_webrtc PRIVATE
        "${LIBCHIAKING_LIBDATACHANNEL_LIBRARY}" "${LIBCHIAKING_LIBJUICE_LIBRARY}"
        "${LIBCHIAKING_LIBSRTP_LIBRARY}" "${LIBCHIAKING_USRSCTP_LIBRARY}"
        OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
    set(LIBCHIAKING_HAS_LIBDATACHANNEL 1)
else()
    add_library(libchiaking_webrtc STATIC src/platform/webrtc/unavailable.cpp)
endif()
target_link_libraries(libchiaking_webrtc PUBLIC libchiaking)
libchiaking_enable_strict_warnings(libchiaking_webrtc)
message(STATUS "libchiaking libdatachannel peer connections: ${LIBCHIAKING_HAS_LIBDATACHANNEL}")
