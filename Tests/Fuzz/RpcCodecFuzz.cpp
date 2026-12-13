// SPDX-License-Identifier: MPL-2.0
// RPC requests come from clients and responses from the server. Decoding must
// never crash, and anything that decodes and encodes again must decode again.
#include "SagaEngine/Replication/RPC.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace SagaEngine::Replication;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    RPCRequest request;
    if (RPCCodec::DecodeRequest(data, size, 7, 11, request))
    {
        std::vector<std::uint8_t> encoded;
        RPCRequest again;
        if (RPCCodec::EncodeRequest(request, encoded) &&
            !RPCCodec::DecodeRequest(encoded.data(), encoded.size(), 7, 11, again))
        {
            std::fprintf(stderr, "fuzz: an RPC request did not decode after re-encoding\n");
            std::abort();
        }
    }

    RPCResponse response;
    if (RPCCodec::DecodeResponse(data, size, response))
    {
        std::vector<std::uint8_t> encoded;
        RPCResponse again;
        if (RPCCodec::EncodeResponse(response, encoded) &&
            !RPCCodec::DecodeResponse(encoded.data(), encoded.size(), again))
        {
            std::fprintf(stderr, "fuzz: an RPC response did not decode after re-encoding\n");
            std::abort();
        }
    }
    return 0;
}
