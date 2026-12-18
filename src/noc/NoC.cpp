#include "NoC.h"

#include <algorithm>
#include <limits>

namespace DRAMSys
{

NoC::NoC(const sc_core::sc_module_name& name,
         sc_core::sc_time hopDelay,
         std::uint64_t targetWindowSize) :
    sc_core::sc_module(name),
    targetSockets("targetSockets", kNumNodes),
    initiatorSockets("initiatorSockets", kNumNodes),
    hopDelay(hopDelay),
    targetWindowSize(targetWindowSize)
{
    if (targetWindowSize == 0)
    {
        SC_REPORT_FATAL(this->name(), "targetWindowSize must be greater than zero");
    }

    for (std::size_t i = 0; i < kNumNodes; ++i)
    {
        const int socketId = static_cast<int>(i);
        targetSockets[i].register_nb_transport_fw(this, &NoC::nbTransportFw, socketId);
        targetSockets[i].register_b_transport(this, &NoC::bTransport, socketId);
        targetSockets[i].register_transport_dbg(this, &NoC::transportDbg, socketId);
        initiatorSockets[i].register_nb_transport_bw(this, &NoC::nbTransportBw, socketId);
        initiatorSockets[i].register_invalidate_direct_mem_ptr(
            this, &NoC::invalidateDirectMemPtr, socketId);
    }
}

std::size_t NoC::nodeId(std::size_t row, std::size_t col)
{
    return row * kCols + col;
}

std::size_t NoC::rowOf(std::size_t node)
{
    return node / kCols;
}

std::size_t NoC::colOf(std::size_t node)
{
    return node % kCols;
}

std::size_t NoC::hopCount(std::size_t source, std::size_t destination)
{
    const std::size_t rowDistance =
        std::max(rowOf(source), rowOf(destination)) - std::min(rowOf(source), rowOf(destination));
    const std::size_t colDistance =
        std::max(colOf(source), colOf(destination)) - std::min(colOf(source), colOf(destination));
    return rowDistance + colDistance;
}

std::size_t NoC::decodeTarget(std::uint64_t address) const
{
    return static_cast<std::size_t>(address / targetWindowSize);
}

bool NoC::rangeWithinTarget(const tlm::tlm_generic_payload& trans,
                            std::size_t target) const
{
    const std::uint64_t address = trans.get_address();
    const std::uint64_t length = trans.get_data_length();
    if (length == 0)
    {
        return true;
    }
    if (address > std::numeric_limits<std::uint64_t>::max() - (length - 1))
    {
        return false;
    }
    return decodeTarget(address + length - 1) == target;
}

void NoC::recordRoute(std::size_t source, std::size_t destination)
{
    ++transactionsRouted_;
    totalHops_ += hopCount(source, destination);
}

void NoC::resetStats()
{
    transactionsRouted_ = 0;
    totalHops_ = 0;
}

tlm::tlm_sync_enum NoC::nbTransportFw(int id,
                                      tlm::tlm_generic_payload& trans,
                                      tlm::tlm_phase& phase,
                                      sc_core::sc_time& delay)
{
    const std::size_t source = static_cast<std::size_t>(id);

    if (phase == tlm::BEGIN_REQ)
    {
        const std::size_t destination = decodeTarget(trans.get_address());
        if (destination >= kNumNodes || !rangeWithinTarget(trans, destination))
        {
            trans.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE);
            phase = tlm::BEGIN_RESP;
            return tlm::TLM_COMPLETED;
        }

        activeRoutes[&trans] = Route{source, destination};
        recordRoute(source, destination);
        delay += hopDelay * static_cast<double>(hopCount(source, destination));

        const tlm::tlm_sync_enum status =
            initiatorSockets[destination]->nb_transport_fw(trans, phase, delay);
        if (status == tlm::TLM_COMPLETED)
        {
            activeRoutes.erase(&trans);
        }
        return status;
    }

    auto routeIt = activeRoutes.find(&trans);
    if (routeIt == activeRoutes.end())
    {
        const std::size_t destination = decodeTarget(trans.get_address());
        if (destination >= kNumNodes)
        {
            trans.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE);
            return tlm::TLM_COMPLETED;
        }

        const tlm::tlm_sync_enum status =
            initiatorSockets[destination]->nb_transport_fw(trans, phase, delay);
        if (phase == tlm::END_RESP || status == tlm::TLM_COMPLETED)
        {
            activeRoutes.erase(&trans);
        }
        return status;
    }

    const std::size_t destination = routeIt->second.destination;
    const tlm::tlm_sync_enum status =
        initiatorSockets[destination]->nb_transport_fw(trans, phase, delay);
    if (phase == tlm::END_RESP || status == tlm::TLM_COMPLETED)
    {
        activeRoutes.erase(&trans);
    }
    return status;
}

tlm::tlm_sync_enum NoC::nbTransportBw(int id,
                                      tlm::tlm_generic_payload& trans,
                                      tlm::tlm_phase& phase,
                                      sc_core::sc_time& delay)
{
    (void)id;
    const auto routeIt = activeRoutes.find(&trans);
    if (routeIt == activeRoutes.end())
    {
        trans.set_response_status(tlm::TLM_GENERIC_ERROR_RESPONSE);
        return tlm::TLM_COMPLETED;
    }

    const Route route = routeIt->second;
    delay += hopDelay * static_cast<double>(hopCount(route.source, route.destination));

    const tlm::tlm_sync_enum status =
        targetSockets[route.source]->nb_transport_bw(trans, phase, delay);
    if (status == tlm::TLM_COMPLETED || phase == tlm::END_RESP)
    {
        activeRoutes.erase(&trans);
    }
    return status;
}

void NoC::bTransport(int id, tlm::tlm_generic_payload& trans, sc_core::sc_time& delay)
{
    const std::size_t source = static_cast<std::size_t>(id);
    const std::size_t destination = decodeTarget(trans.get_address());

    if (destination >= kNumNodes || !rangeWithinTarget(trans, destination))
    {
        trans.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE);
        return;
    }

    recordRoute(source, destination);
    delay += hopDelay * static_cast<double>(hopCount(source, destination));
    initiatorSockets[destination]->b_transport(trans, delay);
}

unsigned int NoC::transportDbg(int id, tlm::tlm_generic_payload& trans)
{
    (void)id;
    const std::size_t destination = decodeTarget(trans.get_address());
    if (destination >= kNumNodes || !rangeWithinTarget(trans, destination))
    {
        trans.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE);
        return 0;
    }

    return initiatorSockets[destination]->transport_dbg(trans);
}

void NoC::invalidateDirectMemPtr(int id,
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

} // namespace DRAMSys
