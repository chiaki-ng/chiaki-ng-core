#include "libchiaking/platform/dtls/mbedtls/provider.hpp"
#include "tests/unit/core/net/kakusan/udp_transport_cases.hpp"

namespace net_kakusan_test {
namespace {

INSTANTIATE_TYPED_TEST_SUITE_P(
    MbedTlsSecurity, UdpTransport,
    ::testing::Types<
        libchiaking::platform::mbedtls::MbedTlsSecureDatagramProvider>);

}  // namespace
}  // namespace net_kakusan_test
