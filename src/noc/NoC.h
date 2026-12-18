#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>
#include <tlm_utils/simple_target_socket.h>

namespace DRAMSys
{

// A simple functional 2x2 mesh NoC.
//
// Node layout (node id = row * 2 + col):
//
//     0 --- 1
//     |     |
//     2 --- 3
//
// External initiators bind to targetSockets[0..3]. External targets, such as
// DRAMSys instances, bind to initiatorSockets[0..3]. Routing is deterministic
// XY routing. The model accounts for hop latency only; it does not model
// router contention or buffering.
class NoC : public sc_core::sc_module
{
public:
    static constexpr std::size_t kRows = 2;
    static constexpr std::size_t kCols = 2;
    static constexpr std::size_t kNumNodes = kRows * kCols;

    using TargetSocket = tlm_utils::simple_target_socket_tagged_optional<NoC>;
    using InitiatorSocket = tlm_utils::simple_initiator_socket_tagged<NoC>;

    // Upstream ports. External initiators bind their initiator sockets here.
    sc_core::sc_vector<TargetSocket> targetSockets;

    // Downstream ports. External targets bind their target sockets here.
    sc_core::sc_vector<InitiatorSocket> initiatorSockets;

    explicit NoC(const sc_core::sc_module_name& name,
                 sc_core::sc_time hopDelay = sc_core::sc_time(1, sc_core::SC_NS),
                 std::uint64_t targetWindowSize = (std::uint64_t{1} << 32));

    static std::size_t nodeId(std::size_t row, std::size_t col);
    static std::size_t rowOf(std::size_t node);
    static std::size_t colOf(std::size_t node);
    static std::size_t hopCount(std::size_t source, std::size_t destination);

    // Each target owns a contiguous address window of targetWindowSize bytes.
    std::size_t decodeTarget(std::uint64_t address) const;

    std::uint64_t transactionsRouted() const { return transactionsRouted_; }
    std::uint64_t totalHops() const { return totalHops_; }
    void resetStats();

private:
    struct Route
    {
        std::size_t source;
        std::size_t destination;
    };

    tlm::tlm_sync_enum nbTransportFw(int id,
                                     tlm::tlm_generic_payload& trans,
                                     tlm::tlm_phase& phase,
                                     sc_core::sc_time& delay);
    tlm::tlm_sync_enum nbTransportBw(int id,
                                     tlm::tlm_generic_payload& trans,
                                     tlm::tlm_phase& phase,
                                     sc_core::sc_time& delay);
    void bTransport(int id, tlm::tlm_generic_payload& trans, sc_core::sc_time& delay);
    unsigned int transportDbg(int id, tlm::tlm_generic_payload& trans);
    void invalidateDirectMemPtr(int id,
                                sc_dt::uint64 startRange,
                                sc_dt::uint64 endRange);

    bool rangeWithinTarget(const tlm::tlm_generic_payload& trans,
                           std::size_t target) const;
    void recordRoute(std::size_t source, std::size_t destination);

    sc_core::sc_time hopDelay;
    std::uint64_t targetWindowSize;
    std::unordered_map<const tlm::tlm_generic_payload*, Route> activeRoutes;
    std::uint64_t transactionsRouted_ = 0;
    std::uint64_t totalHops_ = 0;
};

} // namespace DRAMSys
