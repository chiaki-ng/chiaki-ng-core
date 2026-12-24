set(libchiaking_test_fixtures
    LIBCHIAKING_PSN_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/psn"
    LIBCHIAKING_CONSOLE_REPLY_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/console_replies"
    LIBCHIAKING_PLAY_TRANSCRIPTS="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/play/transcripts"
    LIBCHIAKING_GRAPHQL_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/core/psn/graphql"
    LIBCHIAKING_JSON_STRICT_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/json/strict_corpus.txt"
    LIBCHIAKING_BASE64URL_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/kakusan/draft-05"
    LIBCHIAKING_WIRE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/kakusan/draft-05")

add_library(libchiaking_test_support INTERFACE)
target_include_directories(libchiaking_test_support INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(libchiaking_test_support INTERFACE libchiaking_vendored_headers)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    target_compile_options(libchiaking_test_support INTERFACE /UNDEBUG)
else()
    target_compile_options(libchiaking_test_support INTERFACE -UNDEBUG)
endif()

add_library(libchiaking_test_crypto STATIC tests/support/crypto/software_crypto.cpp)
target_include_directories(libchiaking_test_crypto PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(libchiaking_test_crypto PUBLIC libchiaking)
libchiaking_enable_strict_warnings(libchiaking_test_crypto)
if(NOT (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC"))
    target_compile_options(libchiaking_test_crypto PRIVATE -O2)
endif()


if(LIBCHIAKING_KAKUSAN)
    set(libchiaking_tests_have_kakusan 1)
else()
    set(libchiaking_tests_have_kakusan 0)
endif()

set(libchiaking_test_excludes)
if(LIBCHIAKING_CLOUD)
    list(APPEND libchiaking_test_excludes "/cloud_left_out_tests\\.cpp$")
else()
    list(APPEND libchiaking_test_excludes
        "/tests/unit/core/cloud/"
        "/tests/unit/api/cloud/"
        "/tests/unit/core/psn/gk/"
        "/tests/unit/core/play/adapters/cloud_launch/"
        "/tests/unit/core/play/adapters/links/cloud/"
        "/tests/unit/core/catalog/usecases/(cloud_stream|legacy_cloud_stream|show_details|list_games|clear_for_launch|launch_checks|recently_played|read_)"
        "/tests/unit/core/catalog/model/(cloud_stream|legacy_cloud_stream|my_games)/"
        "/tests/unit/api/catalog/(cloud_streaming|fetch_joining|fetch_progress|for_sale|held_answers|launch|library|listing|ownership_recheck|premium_category|refusal_memory|regional_store|shared_requests|storefront)_tests\\.cpp$"
        "/tests/unit/core/catalog/adapters/ps/(cloud_game_resolver|old_service_shelves|ownership_records|ps5_library|ps5_store_lists|public_store_walk|store_app_title_[a-z]+|streaming_copies)_tests\\.cpp$"
        "/tests/unit/core/catalog/model/(launch_verdict|library/learned_concepts)_tests\\.cpp$"
        "/tests/unit/core/play/adapters/start/(cloud_link_configuration|link_request_preferences)_tests\\.cpp$"
        "/tests/unit/core/play/adapters/links/(link_configuration_tuning|link_failure_cloud)_tests\\.cpp$"
        "/tests/unit/core/net/protocol/senkusha/client_adapter_cloud_tests\\.cpp$"
        "/tests/unit/api/catalog/(trusted_clock|users)_tests\\.cpp$"
        "/tests/unit/api/chiaki_ng/cloud_start_tests\\.cpp$"
        "/tests/unit/core/play/openssl/play_cloud_start_tests\\.cpp$"
        "/tests/unit/api/default_platform/stream_kinds_cloud_tests\\.cpp$"
        "/tests/unit/core/play/default_platform/adapters/(start/link_secret|links/link_driver_(idle|cancel|running|surround|versions))_tests\\.cpp$")
    set(libchiaking_tests_needing_cloud
        ChiakiNgHttpCalls.AreRecordedWithTheirContextAndCredentials
        ClientsOnTheDefaultAssembly.TheCatalogIsCancelledByItsStop
        EveryCatalogCache.*
        GameImages.AreDroppedWhenRefreshedDetailsNoLongerShowThem
        ProviderReach.KeepsACloudStartOnTheProviders)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/tests/googletest.cmake")

set(libchiaking_tests_filtered_out ${libchiaking_tests_needing_cloud})
if(NOT LIBCHIAKING_PS5_CLOUD_LAUNCH)
    set(libchiaking_tests_needing_ps5_cloud_launch
        ChiakiNgCloudStart.ClearsAndStartsATitleOrRefusesItTyped
        ChiakiNgHttpCalls.AreRecordedWithTheirContextAndCredentials
        ClientsOnTheDefaultAssembly.TheCatalogIsCancelledByItsStop
        CloudAudioRequest.CarriesTheSelectedLayoutIntoTheStartRequest
        CloudDatacenterPick.AbortsCleanlyWhenCancelledWhileWaiting
        CloudDatacenterPick.FallsBackToTheAutomaticChoiceAfterTheTimeout
        CloudDatacenterPick.MakesNoForcedSelectionWhenAutomaticIsPicked
        CloudDatacenterPick.TakesTheUsersPickAndRejectsUnknownNames
        CloudDatacenters.AreNotRecordedByALaunchWithAForcedChoice
        CloudLaunchChecks.AsksToAddACatalogTitleToTheLibraryFirst
        CloudLaunchChecks.ProvisionsAClearedTitle
        CloudLaunchChecks.RefusesAMissingUserBeforeAnyRequest
        CloudLaunchChecks.StopsWhenTheCatalogCannotAnswer
        CloudLaunchClearedTitle.AsksTheCatalogWhenClearedForAnotherTitle
        CloudLaunchClearedTitle.ReportsARefusalWithoutAskingTheCatalog
        CloudLaunchClearedTitle.RetriesWithoutAskingTheCatalog
        CloudLaunchClearedTitle.StartsWithoutAskingTheCatalog
        CloudLaunchRefusals.LogsARefusedTrialLaunchWithThePsReply
        CloudLaunchRefusals.LogsThatARefusedTrialLaunchWasRemembered
        CloudLaunchRefusals.ReportsANoGameRefusalToTheCatalogOnce
        CloudLaunchRefusals.ReportsNoOtherRefusalToTheCatalog
        CloudLaunchRefusals.ReportsNothingWhenARetryStarts
        CloudLaunchRetry.RemembersACloudStreamRefusalOfAnOwnedTitle
        CloudLaunchRun.LaunchesAGameReleasedByPsTime
        CloudLaunchRun.LaunchesAnUnrestrictedGameWithoutPsTime
        CloudLaunchRun.NamesAStoredDatacenterThatIsGone
        CloudLaunchRun.ProvisionsAfterTheDeviceCheck
        CloudLaunchRun.ReportsTheStatusOfAFailedGatewayRequest
        CloudLaunchSteps.APs5LaunchReportsOnlyPs5Activities
        CloudLaunchSteps.ReportsEachCatalogCheckBetweenClearingAndReserving
        CloudLaunchTranscript.MatchesCloudStreamBusyLockAndEntitlementRetry
        CloudLaunchTranscript.MatchesCloudStreamClearedTitle
        CloudLaunchTranscript.MatchesCloudStreamMismatchedClearedTitle
        CloudLaunchTranscript.MatchesCloudStreamOwnedTitle
        CloudLaunchWaits.DoesNotRetryAnyOtherRefusal
        CloudLaunchWaits.GivesUpOnATitleThatIsStillNotReady
        CloudLaunchWaits.GivesUpWhenEveryFreshSessionIsRefused
        CloudLaunchWaits.NamesTheReasonAndDelayOfEveryAllocationWait
        CloudLaunchWaits.ReportsAHeldSessionLockAsThreeTypedReportsInOrder
        CloudLaunchWaits.ReportsWaitingWithTypedCounts
        CloudLaunchWaits.RetriesAPs5TitleThatIsNotReadyWithATypedReason
        CloudLaunchWaits.StartsAFreshSessionWhenTheLockIsRefused
        CloudLinkHandshake.EndsWithoutAFailureWhenTheServerShutsDown
        CloudLinkHandshake.FailsWhenTheConsoleEndsTheSession
        CloudLinkHandshake.ReportsEveryLaunchStepOnCloudStream
        CloudLinkHandshakeStop.StopsCleanlyAfterTheHandshakeOnCloudStream
        CloudProvisioning.ReturnsAStereoAllocationOnCloudStream
        CloudProvisioning.ReturnsAStreamReadyAllocationOnCloudStream
        PlayCloudStart.EndsWithTheTypedRefusalWhenTheCatalogRefuses
        PlayCloudStart.LaunchesThroughTheCatalogWithTypedProgress
        PlayCloudStart.PassesAHeldSessionLockOnAsTypedWaits
        ProviderReach.KeepsACloudStartOnTheProviders
    )
    list(APPEND libchiaking_tests_filtered_out ${libchiaking_tests_needing_ps5_cloud_launch})
endif()
if(NOT LIBCHIAKING_PS4_CLOUD_LAUNCH)
    list(APPEND libchiaking_tests_filtered_out
        CloudLaunchChecks.ResolvesAClearedLegacyTitle
        CloudLaunchChecks.StopsALegacyTitleThatNeedsPremium
        CloudLaunchClearedTitle.StartsAnOldServiceTitleWithoutAskingTheCatalog
        CloudLaunchRefusals.ReportsAHeldOldServiceTitleRefusedTwice
        CloudLaunchRefusals.ReportsAResolvedOldServiceTitleWithoutRetrying
        CloudLaunchRefusals.RetriesAHeldOldServiceTitleAfterResolvingIt
        CloudLaunchRetry.AsksForPrivacySettingsTheServiceNeeds
        CloudLaunchRetry.DoesNotRetryAnUnrelatedRefusal
        CloudLaunchRetry.RemembersARefusalThatPersistsAfterResolving
        CloudLaunchRetry.ResolvesAnUnheldTitleOnce
        CloudLaunchRetry.ResolvesTheTitleWhenTheHeldLicenceIsRefused
        CloudLaunchRetry.SkipsTheAccountCheckWhenAsked
        CloudLaunchSteps.AnOldServiceLaunchOfAHeldTitleSkipsResolvingIt
        CloudLaunchSteps.AnOldServiceLaunchReportsItsOwnTitleSteps
        CloudLaunchSteps.ReportsTheOldServiceCatalogChecks
        CloudLaunchTranscript.MatchesLegacyCloudStreamResolvedTitle
        CloudLaunchWaits.RetriesAnOldServiceTitleThatIsNotReadyAndResolvesIt
        CloudLinkHandshake.ReportsEveryLaunchStepOnLegacyCloudStream
        CloudLinkHandshakeStop.StopsCleanlyAfterTheHandshakeOnLegacyCloudStream
        CloudProvisioning.ReturnsAStereoAllocationOnLegacyCloudStream
        CloudProvisioning.ReturnsAStreamReadyAllocationOnLegacyCloudStream
    )
endif()
set(libchiaking_gtest_filter "*")
if(libchiaking_tests_filtered_out)
    list(JOIN libchiaking_tests_filtered_out ":" libchiaking_tests_filtered_out)
    set(libchiaking_gtest_filter "-${libchiaking_tests_filtered_out}")
endif()
libchiaking_gtest_domain(core/utils LIBS libchiaking)
libchiaking_gtest_domain(core/domains LIBS libchiaking
    FOLDERS core/trophies core/messages core/users core/detail)
libchiaking_gtest_domain(api/public LIBS libchiaking
    FOLDERS api/catalog api/network api/consoles api/accounts api/cloud)
libchiaking_gtest_domain(core/net/services LIBS libchiaking libchiaking_test_crypto
    FOLDERS core/net/deadline core/net/ntp core/net/nat/holepunch core/net/nat/stun)
libchiaking_gtest_domain(platform/services LIBS libchiaking
    FOLDERS platform/threading platform/net/address platform/net/sockets platform/net/poller
        platform/dtls/fake platform/factory platform/diagnostics platform/storage
        platform/crypto/provider platform/http/provider platform/websocket/provider)
libchiaking_gtest_domain(core/play/core LIBS libchiaking libchiaking_test_crypto
    DEFINES LIBCHIAKING_HAS_PS5_CLOUD_LAUNCH=$<BOOL:${LIBCHIAKING_PS5_CLOUD_LAUNCH}>
        LIBCHIAKING_HAS_PS4_CLOUD_LAUNCH=$<BOOL:${LIBCHIAKING_PS4_CLOUD_LAUNCH}>
    FOLDERS core/play/model core/play/usecases core/play/adapters/cloud_launch core/play/adapters/start)
libchiaking_gtest_domain(core/party LIBS libchiaking_chiaki_ng libchiaking_media_opus
    IF TARGET libchiaking_media_opus)
libchiaking_gtest_domain(platform/gateway LIBS libchiaking
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/gateway/miniupnpc.cpp"
    IF LIBCHIAKING_MINIUPNPC AND LIBCHIAKING_MINIUPNPC_INCLUDE_DIR AND LIBCHIAKING_MINIUPNPC_LIBRARY)
libchiaking_gtest_domain(core/psn
    LIBS libchiaking
    OPTIONAL_SOURCES graphql/query_documents_tests.cpp
    OPTIONAL_LIBS libchiaking_crypto_openssl)
libchiaking_gtest_domain(core/catalog LIBS libchiaking libchiaking_vendored_headers)
libchiaking_gtest_domain(core/cloud LIBS libchiaking)
libchiaking_gtest_domain(core/consoles LIBS libchiaking libchiaking_vendored_headers)
libchiaking_gtest_domain(core/net/kakusan
    LIBS libchiaking libchiaking_test_crypto
    OPTIONAL_SOURCES software_crypto_openssl_tests.cpp udp_transport_openssl_tests.cpp
        datagram_security_tests.cpp datagram_security_profile_tests.cpp
        datagram_security_staging_tests.cpp
    OPTIONAL_LIBS libchiaking_crypto_openssl libchiaking_dtls_openssl OpenSSL::SSL OpenSSL::Crypto
    IF LIBCHIAKING_KAKUSAN)
foreach(libchiaking_dtls_pairing IN ITEMS both client server)
    set(libchiaking_dtls_pairing_defines)
    if(NOT libchiaking_dtls_pairing STREQUAL "server")
        list(APPEND libchiaking_dtls_pairing_defines DATAGRAM_SECURITY_CLIENT_MBEDTLS=1)
    endif()
    if(NOT libchiaking_dtls_pairing STREQUAL "client")
        list(APPEND libchiaking_dtls_pairing_defines DATAGRAM_SECURITY_SERVER_MBEDTLS=1)
    endif()
    libchiaking_gtest_domain(platform/dtls/mbedtls_${libchiaking_dtls_pairing}
        FOLDERS platform/dtls/mbedtls
        LIBS libchiaking libchiaking_test_crypto libchiaking_dtls_mbedtls libchiaking_dtls_openssl
            OpenSSL::SSL OpenSSL::Crypto
        DEFINES ${libchiaking_dtls_pairing_defines}
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/core/net/kakusan/datagram_security_tests.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/core/net/kakusan/datagram_security_profile_tests.cpp"
        IF LIBCHIAKING_KAKUSAN AND TARGET libchiaking_dtls_mbedtls AND TARGET libchiaking_dtls_openssl)
endforeach()
libchiaking_gtest_domain(platform/dtls/mbedtls_kakusan
    FOLDERS platform/dtls/mbedtls_kakusan
    LIBS libchiaking libchiaking_test_crypto libchiaking_dtls_mbedtls
    IF LIBCHIAKING_KAKUSAN AND TARGET libchiaking_dtls_mbedtls)
libchiaking_gtest_domain(core/kakusan
    LIBS libchiaking
        libchiaking_test_crypto
    OPTIONAL_SOURCES network_end_to_end_openssl_tests.cpp
    OPTIONAL_LIBS libchiaking_dtls_openssl
    IF LIBCHIAKING_KAKUSAN)

if(LIBCHIAKING_KAKUSAN)
    add_executable(net_kakusan_real_socket_smoke tests/unit/core/net/kakusan/real_socket_smoke.cpp)
    libchiaking_enable_strict_warnings(net_kakusan_real_socket_smoke)
    target_include_directories(net_kakusan_real_socket_smoke
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_definitions(net_kakusan_real_socket_smoke PRIVATE ${libchiaking_test_fixtures})
    target_link_libraries(net_kakusan_real_socket_smoke
        PRIVATE libchiaking libchiaking_test_crypto libchiaking_test_support GTest::gtest GTest::gtest_main)
    add_test(NAME net_kakusan_real_socket_smoke COMMAND net_kakusan_real_socket_smoke)
    set_tests_properties(net_kakusan_real_socket_smoke
        PROPERTIES LABELS network SKIP_REGULAR_EXPRESSION "\\[  SKIPPED \\]")
endif()
libchiaking_gtest_domain(core/net/protocol/takion LIBS libchiaking
    OPTIONAL_SOURCES platform_crypto_provider_tests.cpp
    OPTIONAL_LIBS libchiaking_crypto_openssl)
libchiaking_gtest_domain(core/net/protocol/remote_play
    LIBS libchiaking libchiaking_vendored_headers libchiaking_jerasure
    OPTIONAL_SOURCES ecdh_wire_openssl_tests.cpp pairing/cipher_openssl_tests.cpp
        pairing/request_openssl_tests.cpp stream/forwarded_source_tests.cpp stream/launch_spec_openssl_tests.cpp
    OPTIONAL_LIBS libchiaking_crypto_openssl)
libchiaking_gtest_domain(core/net/protocol/senkusha LIBS libchiaking)
libchiaking_gtest_domain(api/chiaki_ng LIBS libchiaking_chiaki_ng libchiaking_crypto_openssl
    DEFINES LIBCHIAKING_TESTS_HAVE_KAKUSAN=${libchiaking_tests_have_kakusan}
    IF TARGET libchiaking_chiaki_ng AND TARGET libchiaking_crypto_openssl)
libchiaking_gtest_domain(api/default_platform
    LIBS libchiaking_default_platform libchiaking libchiaking_chiaki_ng
    IF TARGET libchiaking_default_platform)
libchiaking_gtest_domain(core/net/nat/ice LIBS libchiaking libchiaking_test_crypto IF LIBCHIAKING_KAKUSAN)
libchiaking_gtest_domain(core/net/transport
    LIBS libchiaking)
libchiaking_gtest_domain(platform/net/posix LIBS libchiaking IF NOT WIN32)
libchiaking_gtest_domain(platform/net/win32 LIBS libchiaking IF WIN32)
libchiaking_gtest_domain(platform/webrtc LIBS libchiaking_webrtc IF LIBCHIAKING_HAS_LIBDATACHANNEL)
libchiaking_gtest_domain(platform/crypto/openssl LIBS libchiaking_crypto_openssl libchiaking
    IF TARGET libchiaking_crypto_openssl)
libchiaking_gtest_domain(platform/crypto/boringssl LIBS libchiaking_crypto_boringssl libchiaking
    IF LIBCHIAKING_CRYPTO_BORINGSSL)
libchiaking_gtest_domain(platform/crypto/armv8
    LIBS libchiaking_crypto_armv8 libchiaking_crypto_openssl libchiaking
    IF TARGET libchiaking_crypto_armv8 AND TARGET libchiaking_crypto_openssl)
libchiaking_gtest_domain(platform/crypto/micro_ecc
    LIBS libchiaking_crypto_micro_ecc libchiaking_crypto_openssl libchiaking
    IF TARGET libchiaking_crypto_micro_ecc AND TARGET libchiaking_crypto_openssl)
set(libchiaking_openssl_vectors "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/platform/crypto/openssl")
libchiaking_gtest_domain(platform/crypto/software
    LIBS libchiaking_crypto_software libchiaking_crypto_micro_ecc libchiaking_crypto_openssl libchiaking
    DEFINES PLATFORM_CRYPTO_PORTABLE=1
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/crypto/portable_crypto.cpp"
        "${libchiaking_openssl_vectors}/digests_tests.cpp"
        "${libchiaking_openssl_vectors}/ed25519_tests.cpp"
        "${libchiaking_openssl_vectors}/p256_tests.cpp"
        "${libchiaking_openssl_vectors}/scrypt_tests.cpp"
    IF TARGET libchiaking_crypto_software AND TARGET libchiaking_crypto_openssl)
libchiaking_gtest_domain(platform/http/curl LIBS libchiaking_curl IF LIBCHIAKING_CURL)
libchiaking_gtest_domain(platform/websocket/curl LIBS libchiaking_curl
    OPTIONAL_SOURCES aia_chain_tests.cpp
    OPTIONAL_LIBS libchiaking_crypto_openssl OpenSSL::Crypto
    IF LIBCHIAKING_CURL)
libchiaking_gtest_domain(platform/curl LIBS libchiaking_curl IF LIBCHIAKING_CURL)
libchiaking_gtest_domain(core/play/adapters/links
    LIBS libchiaking libchiaking_test_crypto)
libchiaking_gtest_domain(core/play/adapters/media LIBS libchiaking
    OPTIONAL_SOURCES audio_decoder_tests.cpp microphone_encoder_tests.cpp opus_audio_decoder_tests.cpp
        voice_encoder_tests.cpp
    OPTIONAL_LIBS libchiaking_media_opus PkgConfig::LIBCHIAKING_OPUS)
libchiaking_gtest_domain(core/play/adapters/session LIBS libchiaking)
libchiaking_gtest_domain(core/play/openssl LIBS libchiaking libchiaking_crypto_openssl
    IF TARGET libchiaking_crypto_openssl AND NOT WIN32)
libchiaking_gtest_domain(core/play/default_platform LIBS libchiaking_default_platform libchiaking
    IF TARGET libchiaking_default_platform AND NOT WIN32)

option(LIBCHIAKING_NETWORK_TESTS "Run the tests labelled network, which need a real network interface" OFF)
if(NOT LIBCHIAKING_NETWORK_TESTS AND LIBCHIAKING_KAKUSAN)
    set_tests_properties(net_kakusan_real_socket_smoke PROPERTIES DISABLED TRUE)
endif()
if(TARGET libchiaking_dtls_openssl AND LIBCHIAKING_KAKUSAN)
    target_link_libraries(net_kakusan_real_socket_smoke PRIVATE libchiaking_dtls_openssl)
    target_compile_definitions(net_kakusan_real_socket_smoke PRIVATE WIRE_TEST_DTLS_OPENSSL=1)
endif()
if(TARGET platform_webrtc_gtests)
    target_include_directories(platform_webrtc_gtests SYSTEM PRIVATE "${LIBCHIAKING_LIBDATACHANNEL_INCLUDE_DIR}")
    target_compile_definitions(platform_webrtc_gtests PRIVATE RTC_ENABLE_MEDIA=1 RTC_ENABLE_WEBSOCKET=0 RTC_STATIC)
    target_link_libraries(platform_webrtc_gtests PRIVATE
        "${LIBCHIAKING_LIBDATACHANNEL_LIBRARY}" "${LIBCHIAKING_LIBJUICE_LIBRARY}"
        "${LIBCHIAKING_LIBSRTP_LIBRARY}" "${LIBCHIAKING_USRSCTP_LIBRARY}" OpenSSL::SSL OpenSSL::Crypto)
endif()
if(TARGET platform_gateway_gtests)
    target_include_directories(platform_gateway_gtests SYSTEM PRIVATE "${LIBCHIAKING_MINIUPNPC_INCLUDE_DIR}")
    if(WIN32 AND LIBCHIAKING_MINIUPNPC_STATIC)
        target_compile_definitions(platform_gateway_gtests PRIVATE MINIUPNP_STATICLIB)
    endif()
endif()

if(TARGET libchiaking_crypto_openssl AND TARGET libchiaking_dtls_openssl AND LIBCHIAKING_KAKUSAN)
    add_executable(kakusan_host_demo tests/tools/kakusan_host_demo.cpp)
    target_include_directories(kakusan_host_demo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kakusan_host_demo
        PRIVATE libchiaking
            libchiaking_crypto_openssl libchiaking_dtls_openssl)
    libchiaking_enable_strict_warnings(kakusan_host_demo)
endif()

function(libchiaking_add_guard name script)
    add_test(NAME ${name}
        COMMAND "${CMAKE_COMMAND}" ${ARGN} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/${script}.cmake")
endfunction()

set(libchiaking_source_dir "${CMAKE_CURRENT_SOURCE_DIR}")
libchiaking_add_guard(platform_no_takion_dependency PlatformNoTakionGuard
    -DPLATFORM_DIR=${libchiaking_source_dir}/include/libchiaking/platform)
libchiaking_add_guard(public_faces_guard PublicFacesGuard -DSOURCE_DIR=${libchiaking_source_dir})
libchiaking_add_guard(face_api_guard FaceApiGuard -DSOURCE_DIR=${libchiaking_source_dir})
libchiaking_add_guard(platform_no_vendor_headers PlatformVendorHeaderGuard
    -DINCLUDE_DIR=${libchiaking_source_dir}/include/libchiaking)
libchiaking_add_guard(openssl_headers_stay_in_the_binding OpenSslHeaderGuard
    -DSOURCE_ROOT=${libchiaking_source_dir})
libchiaking_add_guard(platform_provider_boundaries PlatformProviderBoundaryGuard
    -DPLATFORM_SOURCE_DIR=${libchiaking_source_dir}/src/platform)
libchiaking_add_guard(play_launch_secrets_guard PlayLaunchSecretsGuard -DSOURCE_DIR=${libchiaking_source_dir})
libchiaking_add_guard(threading_through_the_provider ProviderBypassGuard
    -DSOURCE_ROOT=${libchiaking_source_dir} -DBYPASS_RULE=threading)
libchiaking_add_guard(clocks_through_the_provider ProviderBypassGuard
    -DSOURCE_ROOT=${libchiaking_source_dir} -DBYPASS_RULE=clocks)
libchiaking_add_guard(core_builds_no_stock_clock ProviderBypassGuard
    -DSOURCE_ROOT=${libchiaking_source_dir} -DBYPASS_RULE=core_stock_clocks)
libchiaking_add_guard(core_has_no_os_conditionals ProviderBypassGuard
    -DSOURCE_ROOT=${libchiaking_source_dir} -DBYPASS_RULE=core_os_conditionals)

set(libchiaking_package_prefix_path ${CMAKE_PREFIX_PATH})
list(JOIN libchiaking_package_prefix_path "|" libchiaking_package_prefix_argument)
add_test(NAME package_install_consumer
    COMMAND "${CMAKE_COMMAND}"
        "-DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}"
        "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/package_install_consumer"
        "-DPREFIX_PATH=${libchiaking_package_prefix_argument}"
        "-DGENERATOR=${CMAKE_GENERATOR}"
        "-DKAKUSAN=${LIBCHIAKING_KAKUSAN}"
        "-DBUILD_TYPE=${CMAKE_BUILD_TYPE}"
        "-DCONFIG_ARGS=$<$<BOOL:$<CONFIG>>:--config;$<CONFIG>>"
        "-DCURL_ROOT=${CURL_ROOT}"
        "-DOPENSSL_ROOT_DIR=${OPENSSL_ROOT_DIR}"
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
        "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DOpenSSL_DIR=${OpenSSL_DIR}"
        "-DCMAKE_C_FLAGS=${CMAKE_C_FLAGS}"
        "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
        "-DCMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/InstallConsumer.cmake")
set_tests_properties(package_install_consumer PROPERTIES TIMEOUT 600 RUN_SERIAL TRUE)

foreach(libchiaking_takion_case IN ITEMS
        "accepts_defaults;9;20;12;23;FALSE"
        "accepts_cloud_stream_only_on_cloud_stream;9;20;12;25;FALSE"
        "rejects_cloud_stream_only_on_ps4;21;15;9;12;TRUE"
        "rejects_cloud_stream_only_on_ps5;9;23;9;12;TRUE"
        "rejects_cloud_stream_only_on_legacy_cloud_stream;9;15;25;12;TRUE"
        "rejects_v22_on_cloud_stream;9;15;9;22;TRUE"
        "rejects_v24_on_cloud_stream;9;15;9;24;TRUE"
        "rejects_v8;8;15;9;12;TRUE"
        "rejects_non_numbers;9;15;9;x;TRUE")
    list(GET libchiaking_takion_case 0 libchiaking_takion_case_name)
    list(GET libchiaking_takion_case 1 libchiaking_takion_case_ps4)
    list(GET libchiaking_takion_case 2 libchiaking_takion_case_ps5)
    list(GET libchiaking_takion_case 3 libchiaking_takion_case_legacy_cloud_stream)
    list(GET libchiaking_takion_case 4 libchiaking_takion_case_cloud_stream)
    list(GET libchiaking_takion_case 5 libchiaking_takion_case_fails)
    add_test(NAME takion_version_settings_${libchiaking_takion_case_name}
        COMMAND "${CMAKE_COMMAND}"
            -DLIBCHIAKING_TAKION_VERSION_PS4=${libchiaking_takion_case_ps4}
            -DLIBCHIAKING_TAKION_VERSION_PS5=${libchiaking_takion_case_ps5}
            -DLIBCHIAKING_TAKION_VERSION_LEGACY_CLOUD_STREAM=${libchiaking_takion_case_legacy_cloud_stream}
            -DLIBCHIAKING_TAKION_VERSION_CLOUD_STREAM=${libchiaking_takion_case_cloud_stream}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TakionVersions.cmake")
    set_tests_properties(takion_version_settings_${libchiaking_takion_case_name}
        PROPERTIES WILL_FAIL ${libchiaking_takion_case_fails})
endforeach()
