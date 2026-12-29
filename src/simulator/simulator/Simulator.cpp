/*
 * Copyright (c) 2023, RPTU Kaiserslautern-Landau
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 * 1. Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its
 *    contributors may be used to endorse or promote products derived from
 *    this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER
 * OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
 * LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
 * NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * Authors:
 *    Derek Christ
 */

#include "Simulator.h"

#include "SimpleInitiator.h"
#include "generator/TrafficGenerator.h"
#include "hammer/RowHammer.h"
#include "player/StlPlayer.h"
#include "util.h"

#include <cstdint>
#include <string>

Simulator::Simulator(DRAMSys::Config::Configuration configuration, std::filesystem::path baseConfig) :
    storageEnabled(configuration.simconfig.StoreMode == DRAMSys::Config::StoreModeType::Store),
    memoryManager(storageEnabled),
    configuration(std::move(configuration)),
    baseConfig(baseConfig)
{
    constexpr std::size_t numDramSys = DRAMSys::NoC_2x2::kRows * DRAMSys::NoC_2x2::kCols;
    dramSys.reserve(numDramSys);

    auto createDramSys = [this](std::size_t index, std::uint64_t addressOffset)
    {
        auto instanceConfig = this->configuration;
        instanceConfig.simconfig.AddressOffset = addressOffset;

        const std::string name = "DRAMSys_" + std::to_string(index);
        dramSys.emplace_back(
            std::make_unique<DRAMSys::DRAMSys>(name.c_str(), instanceConfig));
    };

    createDramSys(0, 0);

    const std::uint64_t targetWindowSize =
        dramSys.front()->getMemSpec().getSimMemSizeInBytes();
    if (targetWindowSize == 0)
    {
        SC_REPORT_FATAL("Simulator", "DRAMSys memory size must be greater than zero");
        std::abort(); // Silence warning
    }

#ifdef SKC_NOC
    noc = std::make_unique<DRAMSys::NoC_Skc>(
        "NoC", sc_core::sc_time(1, sc_core::SC_NS), targetWindowSize);
#else
    noc = std::make_unique<DRAMSys::NoC_2x2>(
        "NoC", sc_core::sc_time(1, sc_core::SC_NS), targetWindowSize);
#endif

    for (std::size_t i = 1; i < numDramSys; ++i)
        createDramSys(i, i * targetWindowSize);

    for (std::size_t i = 0; i < numDramSys; ++i)
        noc->initiatorSockets[i].bind(dramSys[i]->tSocket);

    terminateInitiator = [this]()
    {
        terminatedInitiators++;

        if (terminatedInitiators == initiators.size())
            sc_core::sc_stop();
    };

    finishTransaction = [this]()
    {
        transactionsFinished++;

        if (this->configuration.simconfig.SimulationProgressBar.value_or(false))
            loadBar(transactionsFinished, totalTransactions);
    };

    if (!configuration.tracesetup.has_value())
    {
        SC_REPORT_FATAL("Simulator", "No traffic initiators specified");
        std::abort(); // Silence warning
    }

    if (this->configuration.tracesetup->size() > noc->NumInitiator)
    {
        SC_REPORT_FATAL("Simulator", "NoC supports at most four initiators");
        std::abort(); // Silence warning
    }

    std::size_t initiatorIndex = 0;
    for (const auto& initiatorConfig : *this->configuration.tracesetup)
    {
        auto initiator = instantiateInitiator(initiatorConfig);
        totalTransactions += initiator->totalRequests();
        initiator->bind(noc->targetSockets[initiatorIndex]);
        initiators.push_back(std::move(initiator));
        ++initiatorIndex;
    }
}

std::unique_ptr<Initiator>
Simulator::instantiateInitiator(const DRAMSys::Config::Initiator& initiator)
{
    const auto& memSpec = dramSys.front()->getMemSpec();
    uint64_t memorySize = memSpec.getSimMemSizeInBytes() * dramSys.size();
    sc_core::sc_time interfaceClk = memSpec.tCK;
    unsigned int defaultDataLength = memSpec.defaultBytesPerBurst;

    return std::visit(
        [=](auto&& config) -> std::unique_ptr<Initiator>
        {
            using T = std::decay_t<decltype(config)>;
            if constexpr (std::is_same_v<T, DRAMSys::Config::TrafficGenerator> ||
                          std::is_same_v<T, DRAMSys::Config::TrafficGeneratorStateMachine>)
            {
                return std::make_unique<TrafficGenerator>(config,
                                                          interfaceClk,
                                                          memorySize,
                                                          defaultDataLength,
                                                          memoryManager,
                                                          finishTransaction,
                                                          terminateInitiator);
            }
            else if constexpr (std::is_same_v<T, DRAMSys::Config::TracePlayer>)
            {
                std::filesystem::path tracePath = baseConfig.parent_path() / config.name;

                std::optional<StlPlayer::TraceType> traceType;

                auto extension = tracePath.extension();
                if (extension == ".stl")
                    traceType = StlPlayer::TraceType::Absolute;
                else if (extension == ".rstl")
                    traceType = StlPlayer::TraceType::Relative;

                if (!traceType.has_value())
                {
                    std::string report = extension.string() + " is not a valid trace format.";
                    SC_REPORT_FATAL("Simulator", report.c_str());
                }

                StlPlayer player(tracePath.c_str(),
                                 config.clkMhz,
                                 defaultDataLength,
                                 *traceType,
                                 storageEnabled);

                return std::make_unique<SimpleInitiator<StlPlayer>>(config.name.c_str(),
                                                                    memoryManager,
                                                                    interfaceClk,
                                                                    std::nullopt,
                                                                    std::nullopt,
                                                                    finishTransaction,
                                                                    terminateInitiator,
                                                                    std::move(player));
            }
            else if constexpr (std::is_same_v<T, DRAMSys::Config::RowHammer>)
            {
                RowHammer hammer(config.numRequests, config.rowIncrement, defaultDataLength);

                return std::make_unique<SimpleInitiator<RowHammer>>(config.name.c_str(),
                                                                    memoryManager,
                                                                    interfaceClk,
                                                                    1,
                                                                    1,
                                                                    finishTransaction,
                                                                    terminateInitiator,
                                                                    std::move(hammer));
            }
        },
        initiator.getVariant());
}

void Simulator::run()
{
    // Store the starting of the simulation in wall-clock time:
    auto start = std::chrono::high_resolution_clock::now();

    // Start the SystemC simulation
    if (configuration.simconfig.SimulationTime.has_value())
    {
        sc_core::sc_start(
            sc_core::sc_time(configuration.simconfig.SimulationTime.value(), sc_core::SC_SEC));
    }
    else
    {
        sc_core::sc_start();
    }

    if (!sc_core::sc_end_of_simulation_invoked())
    {
        SC_REPORT_WARNING("Simulator", "Simulation stopped without explicit sc_stop()");
        sc_core::sc_stop();
    }

    auto finish = std::chrono::high_resolution_clock::now();
    std::chrono::duration<double> elapsed = finish - start;
    std::cout << "Simulation took " + std::to_string(elapsed.count()) + " seconds." << std::endl;
}
