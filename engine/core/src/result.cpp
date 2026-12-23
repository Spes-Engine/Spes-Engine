#include "spes/core/result.h"

namespace spes {

const char* errorCodeName(ErrorCode code) {
    switch (code) {
    case ErrorCode::Unknown:
        return "Unknown";
    case ErrorCode::InvalidArgument:
        return "InvalidArgument";
    case ErrorCode::OutOfRange:
        return "OutOfRange";
    case ErrorCode::OutOfMemory:
        return "OutOfMemory";
    case ErrorCode::NotFound:
        return "NotFound";
    case ErrorCode::AlreadyExists:
        return "AlreadyExists";
    case ErrorCode::IoError:
        return "IoError";
    case ErrorCode::Unsupported:
        return "Unsupported";
    case ErrorCode::InvalidData:
        return "InvalidData";
    case ErrorCode::OutOfDate:
        return "OutOfDate";
    }
    return "Unknown";
}

}  // namespace spes
