#include "NoC.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <utility>

namespace DRAMSys
{

struct NoC_2x2::Impl
{
    struct TransactionContext
    {
        std::size_t source = 0;
        std::size_t destination = 0;
    };

    std::unordered_map<const tlm::tlm_generic_payload*, TransactionContext> transactions;
};

NoC_2x2::NoC_2x2(const sc_core::sc_module_name& name,
                 sc_core::sc_time hopDelay,
                 std::uint64_t targetWindowSize) :
    NoC(name, kRows * kCols, kRows * kCols),
    hopDelay(hopDelay),
    targetWindowSize(targetWindowSize),
    impl(std::make_unique<Impl>())
{
    if (targetWindowSize == 0)
    {
        SC_REPORT_FATAL(this->name(), "targetWindowSize must be greater than zero");
        std::abort();
    }
}

NoC_2x2::~NoC_2x2() = default;

std::size_t NoC_2x2::nodeId(std::size_t row, std::size_t col)
{
    return row * kCols + col;
}

std::size_t NoC_2x2::rowOf(std::size_t node)
{
    return node / kCols;
}

std::size_t NoC_2x2::colOf(std::size_t node)
{
    return node % kCols;
}

std::size_t NoC_2x2::hopCount(std::size_t source, std::size_t destination)
{
    const std::size_t rowDistance =
        std::max(rowOf(source), rowOf(destination)) - std::min(rowOf(source), rowOf(destination));
    const std::size_t colDistance =
        std::max(colOf(source), colOf(destination)) - std::min(colOf(source), colOf(destination));
    return rowDistance + colDistance;
}

std::size_t NoC_2x2::decodeTarget(std::uint64_t address) const
{
    return static_cast<std::size_t>(address / targetWindowSize);
}

bool NoC_2x2::rangeWithinTarget(const tlm::tlm_generic_payload& trans,
                                std::size_t target) const
{
    const std::uint64_t address = trans.get_address();
    const std::uint64_t length = trans.get_data_length();
    if (length == 0)
        return true;
    if (address > std::numeric_limits<std::uint64_t>::max() - (length - 1))
        return false;
    return decodeTarget(address + length - 1) == target;
}

void NoC_2x2::recordRoute(std::size_t source, std::size_t destination)
{
    ++transactionsRouted_;
    totalHops_ += hopCount(source, destination);
}

void NoC_2x2::resetStats()
{
    transactionsRouted_ = 0;
    totalHops_ = 0;
}

tlm::tlm_sync_enum NoC_2x2::upstreamNbTransportFw(int id,
                                                  tlm::tlm_generic_payload& trans,
                                                  tlm::tlm_phase& phase,
                                                  sc_core::sc_time& delay)
{
    const std::size_t port = static_cast<std::size_t>(id);
    if (port >= NumInitiator)
    {
        trans.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
        return tlm::TLM_COMPLETED;
    }

    if (phase == tlm::BEGIN_REQ)
    {
        const tlm::tlm_command command = trans.get_command();
        if (command != tlm::TLM_READ_COMMAND && command != tlm::TLM_WRITE_COMMAND)
        {
            trans.set_response_status(tlm::TLM_COMMAND_ERROR_RESPONSE);
            phase = tlm::BEGIN_RESP;
            return tlm::TLM_COMPLETED;
        }

        const std::uint64_t address = trans.get_address();
        const std::size_t destination = decodeTarget(address);
        if (destination >= NumTarget || !rangeWithinTarget(trans, destination))
        {
            trans.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE);
            phase = tlm::BEGIN_RESP;
            return tlm::TLM_COMPLETED;
        }

        if (initiatorSockets[destination].size() == 0)
        {
            SC_REPORT_ERROR("NoC", "Target socket is not bound");
            trans.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
            return tlm::TLM_COMPLETED;
        }

        Impl::TransactionContext context;
        context.source = port;
        context.destination = destination;
        impl->transactions[&trans] = context;
        recordRoute(port, destination);
        delay += hopDelay * static_cast<double>(hopCount(port, destination));

        const tlm::tlm_sync_enum status =
            initiatorSockets[destination]->nb_transport_fw(trans, phase, delay);
        if (status == tlm::TLM_COMPLETED)
            impl->transactions.erase(&trans);
        return status;
    }

    const auto it = impl->transactions.find(&trans);
    if (it == impl->transactions.end())
    {
        trans.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
        return tlm::TLM_COMPLETED;
    }

    const std::size_t destination = it->second.destination;
    const tlm::tlm_sync_enum status =
        initiatorSockets[destination]->nb_transport_fw(trans, phase, delay);
    if (status == tlm::TLM_COMPLETED)
        impl->transactions.erase(&trans);
    return status;
}

tlm::tlm_sync_enum NoC_2x2::nbTransportBw(int id,
                                          tlm::tlm_generic_payload& trans,
                                          tlm::tlm_phase& phase,
                                          sc_core::sc_time& delay)
{
    (void)id;
    const auto it = impl->transactions.find(&trans);
    if (it == impl->transactions.end())
    {
        SC_REPORT_ERROR("NoC", "Backward transaction has no routing context");
        trans.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
        return tlm::TLM_COMPLETED;
    }

    const std::size_t source = it->second.source;
    if (source >= NumInitiator || targetSockets[source].size() == 0)
    {
        SC_REPORT_ERROR("NoC", "Initiator socket is not bound for backward transaction");
        trans.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
        return tlm::TLM_COMPLETED;
    }

    const tlm::tlm_sync_enum status =
        targetSockets[source]->nb_transport_bw(trans, phase, delay);
    if (status == tlm::TLM_COMPLETED || phase == tlm::END_RESP)
        impl->transactions.erase(&trans);
    return status;
}

void NoC_2x2::bTransport(int id, tlm::tlm_generic_payload& trans, sc_core::sc_time& delay)
{
    const std::size_t port = static_cast<std::size_t>(id);
    if (port >= NumInitiator)
    {
        trans.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
        return;
    }

    const tlm::tlm_command command = trans.get_command();
    if (command != tlm::TLM_READ_COMMAND && command != tlm::TLM_WRITE_COMMAND)
    {
        trans.set_response_status(tlm::TLM_COMMAND_ERROR_RESPONSE);
        return;
    }

    const std::size_t destination = decodeTarget(trans.get_address());
    if (destination >= NumTarget || !rangeWithinTarget(trans, destination))
    {
        trans.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE);
        return;
    }

    if (initiatorSockets[destination].size() == 0)
    {
        SC_REPORT_ERROR("NoC", "Target socket is not bound");
        trans.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
        return;
    }

    recordRoute(port, destination);
    delay += hopDelay * static_cast<double>(hopCount(port, destination));
    initiatorSockets[destination]->b_transport(trans, delay);
}

unsigned int NoC_2x2::transportDbg(int id, tlm::tlm_generic_payload& trans)
{
    const std::size_t port = static_cast<std::size_t>(id);
    if (port >= NumInitiator)
        return 0;

    const std::size_t destination = decodeTarget(trans.get_address());
    if (destination >= NumTarget || initiatorSockets[destination].size() == 0)
        return 0;

    return initiatorSockets[destination]->transport_dbg(trans);
}

void NoC_2x2::invalidateDirectMemPtr(int id,
                                     sc_dt::uint64 startRange,
                                     sc_dt::uint64 endRange)
{
    (void)id;
    for (auto& socket : targetSockets)
    {
        if (socket.size() > 0)
            socket->invalidate_direct_mem_ptr(startRange, endRange);
    }
}

NoC::NoC(const sc_core::sc_module_name& name,
         std::size_t numInitiators,
         std::size_t numTargets) :
    sc_core::sc_module(name),
    NumInitiator(numInitiators),
    NumTarget(numTargets),
    targetSockets("targetSockets", NumInitiator),
    initiatorSockets("initiatorSockets", NumTarget)
{
    for (std::size_t i = 0; i < NumInitiator; ++i)
    {
        const int socketId = static_cast<int>(i);
        targetSockets[i].register_nb_transport_fw(
            this, &NoC::upstreamNbTransportFw, socketId);
        targetSockets[i].register_b_transport(this, &NoC::bTransport, socketId);
        targetSockets[i].register_transport_dbg(this, &NoC::transportDbg, socketId);
    }

    for (std::size_t i = 0; i < NumTarget; ++i)
    {
        const int socketId = static_cast<int>(i);
        initiatorSockets[i].register_nb_transport_bw(this, &NoC::nbTransportBw, socketId);
        initiatorSockets[i].register_invalidate_direct_mem_ptr(
            this, &NoC::invalidateDirectMemPtr, socketId);
    }
}

} // namespace DRAMSys
