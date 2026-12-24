#include "libchiaking/platform/dtls/mbedtls/provider.hpp"
#include "tests/unit/core/kakusan/network_end_to_end_cases.hpp"

namespace kakusan_test {
namespace {

INSTANTIATE_TYPED_TEST_SUITE_P(
    MbedTlsSecurity, NetworkEndToEnd,
    ::testing::Types<
        libchiaking::platform::mbedtls::MbedTlsSecureDatagramProvider>);

}  // namespace
}  // namespace kakusan_test
