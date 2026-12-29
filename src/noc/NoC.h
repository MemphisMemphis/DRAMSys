#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include <systemc>
#include <tlm>
#include <tlm_utils/simple_initiator_socket.h>
#include <tlm_utils/simple_target_socket.h>

namespace DRAMSys
{

// Common DRAMSys-facing NoC interface.
//
// External initiators bind to targetSockets. External targets, such as DRAMSys
// instances, bind to initiatorSockets.
class NoC : public sc_core::sc_module
{
public:
    // Number of external initiators connected through targetSockets.
    const std::size_t NumInitiator;

    // Number of external targets connected through initiatorSockets.
    const std::size_t NumTarget;

    using TargetSocket = tlm_utils::simple_target_socket_tagged_optional<NoC>;
    using InitiatorSocket = tlm_utils::simple_initiator_socket_tagged<NoC>;

    // Upstream ports. External initiators bind their initiator sockets here.
    sc_core::sc_vector<TargetSocket> targetSockets;

    // Downstream ports. External targets bind their target sockets here.
    sc_core::sc_vector<InitiatorSocket> initiatorSockets;

    ~NoC() override = default;

protected:
    explicit NoC(const sc_core::sc_module_name& name,
                 std::size_t numInitiators,
                 std::size_t numTargets);

    virtual tlm::tlm_sync_enum upstreamNbTransportFw(
        int id,
        tlm::tlm_generic_payload& trans,
        tlm::tlm_phase& phase,
        sc_core::sc_time& delay) = 0;
    virtual tlm::tlm_sync_enum nbTransportBw(
        int id,
        tlm::tlm_generic_payload& trans,
        tlm::tlm_phase& phase,
        sc_core::sc_time& delay) = 0;
    virtual void bTransport(int id,
                            tlm::tlm_generic_payload& trans,
                            sc_core::sc_time& delay) = 0;
    virtual unsigned int transportDbg(int id, tlm::tlm_generic_payload& trans) = 0;
    virtual void invalidateDirectMemPtr(int id,
                                        sc_dt::uint64 startRange,
                                        sc_dt::uint64 endRange) = 0;
};

// Lightweight demo NoC with the same four-port DRAMSys-facing interface.
//
// The public 2x2 node layout is:
//
//     0 --- 1
//     |     |
//     2 --- 3
//
// The demo routes transactions directly to the selected target and models
// only the Manhattan hop delay. It is intended for examples and smoke tests
// that do not need the generated SkyeChip/RAPTuner NoC.
class NoC_2x2 : public NoC
{
public:
    static constexpr std::size_t kRows = 2;
    static constexpr std::size_t kCols = 2;

    explicit NoC_2x2(const sc_core::sc_module_name& name,
                     sc_core::sc_time hopDelay = sc_core::sc_time(1, sc_core::SC_NS),
                     std::uint64_t targetWindowSize = (std::uint64_t{1} << 32));
    ~NoC_2x2() override;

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
    struct Impl;

    sc_core::sc_time hopDelay;
    std::uint64_t targetWindowSize;
    std::uint64_t transactionsRouted_ = 0;
    std::uint64_t totalHops_ = 0;
    std::unique_ptr<Impl> impl;

    tlm::tlm_sync_enum upstreamNbTransportFw(
        int id,
        tlm::tlm_generic_payload& trans,
        tlm::tlm_phase& phase,
        sc_core::sc_time& delay) override;
    tlm::tlm_sync_enum nbTransportBw(
        int id,
        tlm::tlm_generic_payload& trans,
        tlm::tlm_phase& phase,
        sc_core::sc_time& delay) override;
    void bTransport(int id,
                    tlm::tlm_generic_payload& trans,
                    sc_core::sc_time& delay) override;
    unsigned int transportDbg(int id,
                              tlm::tlm_generic_payload& trans) override;
    void invalidateDirectMemPtr(int id,
                                sc_dt::uint64 startRange,
                                sc_dt::uint64 endRange) override;

    bool rangeWithinTarget(const tlm::tlm_generic_payload& trans,
                           std::size_t target) const;
    void recordRoute(std::size_t source, std::size_t destination);
};

// DRAMSys-facing wrapper around the generated SkyeChip/RAPTuner NoC.
//
// The public 2x2 node layout is:
//
//     0 --- 1
//     |     |
//     2 --- 3
//
// Internally, each external port is connected to an interior request node of
// the generated 6x6, two-channel SkyeChip NoC, and every generated subordinate
// node is connected back to the DRAMSys-facing adapter.
class NoC_Skc : public NoC
{
public:
    static constexpr std::size_t kRows = 2;
    static constexpr std::size_t kCols = 2;

    // hopDelay is retained for source compatibility with the previous NoC
    // model; the generated NoC owns its own clock and latency model.
    explicit NoC_Skc(const sc_core::sc_module_name& name,
                     sc_core::sc_time hopDelay = sc_core::sc_time(1, sc_core::SC_NS),
                     std::uint64_t targetWindowSize = (std::uint64_t{1} << 32));
    ~NoC_Skc() override;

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
    static constexpr std::size_t kGeneratedNodes = 36;
    static constexpr std::size_t kGeneratedChannels = 2;

    using InternalInitiatorSocket =
        tlm_utils::simple_initiator_socket_tagged_optional<NoC_Skc>;
    using InternalTargetSocket =
        tlm_utils::simple_target_socket_tagged_optional<NoC_Skc>;

    // Upstream adapter ports: one read and one write socket per external port.
    sc_core::sc_vector<InternalInitiatorSocket> upstreamInitiatorSockets;

    // Downstream adapter ports: one read and one write socket per generated
    // subordinate node.
    sc_core::sc_vector<InternalTargetSocket> downstreamTargetSockets;

    std::uint64_t targetWindowSize;
    std::uint64_t transactionsRouted_ = 0;
    std::uint64_t totalHops_ = 0;

    struct Impl;
    std::unique_ptr<Impl> impl;

    tlm::tlm_sync_enum upstreamNbTransportFw(
        int id,
        tlm::tlm_generic_payload& trans,
        tlm::tlm_phase& phase,
        sc_core::sc_time& delay) override;
    tlm::tlm_sync_enum upstreamNbTransportBw(int id,
                                             tlm::tlm_generic_payload& trans,
                                             tlm::tlm_phase& phase,
                                             sc_core::sc_time& delay);
    tlm::tlm_sync_enum downstreamNbTransportFw(int id,
                                               tlm::tlm_generic_payload& trans,
                                               tlm::tlm_phase& phase,
                                               sc_core::sc_time& delay);
    tlm::tlm_sync_enum nbTransportBw(int id,
                                     tlm::tlm_generic_payload& trans,
                                     tlm::tlm_phase& phase,
                                     sc_core::sc_time& delay);
    void bTransport(int id,
                    tlm::tlm_generic_payload& trans,
                    sc_core::sc_time& delay) override;
    unsigned int transportDbg(int id, tlm::tlm_generic_payload& trans) override;
    void invalidateDirectMemPtr(int id,
                                sc_dt::uint64 startRange,
                                sc_dt::uint64 endRange) override;

    bool rangeWithinTarget(const tlm::tlm_generic_payload& trans,
                           std::size_t target) const;
    void recordRoute(std::size_t sourceMeshNode, std::size_t destinationMeshNode);
};

} // namespace DRAMSys
