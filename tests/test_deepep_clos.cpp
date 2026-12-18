// Host-only test. Set EP to the pinned DeepEP source with the build patches applied.
//   CANN=$ASCEND_HOME_PATH
//   ASC=$CANN/aarch64-linux/asc
//   INC="-I$CANN/include -I$ASC -I$ASC/include -I$EP/csrc -I$EP/deep_ep/include"
//   c++ -std=c++20 $INC tests/test_deepep_clos.cpp -L$CANN/lib64 -lc_sec -o test_endpoint
//   LD_LIBRARY_PATH=$CANN/lib64 ./test_endpoint
#include <cassert>
#include <string>
#include <vector>

#include "kernels/comm/scaleup_endpoint.hpp"

// Model a worker whose visible device 0 maps to physical device 5.
extern "C" aclError aclrtGetDevice(int32_t* device) {
    *device = 0;
    return 0;
}

extern "C" aclError aclrtGetPhyDevIdByUserDevId(int32_t device, int32_t* physical_device) {
    assert(device == 0);
    *physical_device = 5;
    return 0;
}

extern "C" const char* aclGetRecentErrMsg() {
    return "unexpected ACL error";
}

int main() {
    using deep_ep::comm::select_scaleup_endpoint;
    std::string eid(16, '\0');
    eid.back() = 1;
    int calls = 0;
    const auto fail = [&]() -> std::vector<EndpointDesc> {
        ++ calls;
        throw 19;  // HcommEndpointGetDescs failed on an unrelated transport.
    };

    const auto desc = select_scaleup_endpoint(eid, 5, 1, true, fail);
    assert(calls == 0);
    assert(desc.protocol == COMM_PROTOCOL_UBC_CTP);
    assert(desc.loc.locType == ENDPOINT_LOC_TYPE_DEVICE and desc.loc.device.devPhyId == 5);
    assert(desc.commAddr.type == COMM_ADDR_TYPE_EID);
    assert(std::memcmp(desc.commAddr.eid, eid.data(), eid.size()) == 0);

    // Unset location fields must retain the defaults supplied by this CANN version.
    EndpointDesc defaults;
    assert(EndpointDescInit(&defaults, 1) == 0);
    assert(desc.loc.device.superDevId == defaults.loc.device.superDevId);
    assert(desc.loc.device.serverIdx == defaults.loc.device.serverIdx);
    assert(desc.loc.device.superPodIdx == defaults.loc.device.superPodIdx);

    // Ambiguous single-domain and unambiguous multi-domain groups still enumerate.
    for (int domains: {1, 2}) {
        const bool single_address_per_rank = domains == 2;
        try {
            select_scaleup_endpoint(eid, 5, domains, single_address_per_rank, fail);
            assert(false);
        } catch (int error) {
            assert(error == 19);
        }
    }
    assert(calls == 2);

    // Non-direct selection matches both protocol and EID.
    auto other_protocol = desc;
    other_protocol.protocol = COMM_PROTOCOL_UB_MEM;
    auto other_eid = desc;
    other_eid.commAddr.eid[0] = 1;
    const auto enumerate = [&]() {
        return std::vector<EndpointDesc>{desc, other_protocol, other_eid};
    };
    for (int domains: {1, 2}) {
        const auto selected = select_scaleup_endpoint(eid, 5, domains, false, enumerate);
        assert(selected.protocol == desc.protocol and selected.commAddr.eid[0] == 0);
    }

    const auto reject = [&](const std::string& address, int device) {
        try {
            select_scaleup_endpoint(address, device, 1, true, fail);
            assert(false);
        } catch (const EPException&) {
        }
    };
    reject(eid, 0);
    reject(eid.substr(1), 5);
    reject(std::string(16, '\0'), 5);
    assert(calls == 2);
}
