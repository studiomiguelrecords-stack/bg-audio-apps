#pragma once

#include <cstdint>

namespace bgvl
{

/// The start of REAPER's IReaperHostApplication, as laid out in memory.
/// Written down here so that the VST3 headers are not needed.
struct HostObject
{
   #if defined (_WIN32) && ! defined (_WIN64)
    #define BGVL_CALL __stdcall
   #else
    #define BGVL_CALL
   #endif
    virtual std::int32_t  BGVL_CALL queryInterface (const char* iid, void** object) = 0;
    virtual std::uint32_t BGVL_CALL addRef() = 0;
    virtual std::uint32_t BGVL_CALL release() = 0;
    virtual void* BGVL_CALL getReaperApi (const char* name) = 0;
    virtual void* BGVL_CALL getReaperParent (std::uint32_t what) = 0; ///< 1: the track, 3: the project.
   #undef BGVL_CALL

    /// Null when the host is not REAPER. The caller has to release it.
    static HostObject* from (void* hostApplication)
    {
        // 79655E36-77EE4267-A573FEF7-4912C27C
       #ifdef _WIN32
        constexpr unsigned char id[16] { 0x36, 0x5E, 0x65, 0x79, 0xEE, 0x77, 0x67, 0x42, 0xA5, 0x73, 0xFE, 0xF7, 0x49, 0x12, 0xC2, 0x7C };
       #else
        constexpr unsigned char id[16] { 0x79, 0x65, 0x5E, 0x36, 0x77, 0xEE, 0x42, 0x67, 0xA5, 0x73, 0xFE, 0xF7, 0x49, 0x12, 0xC2, 0x7C };
       #endif
        void* found = nullptr;
        const bool answered = hostApplication != nullptr && static_cast<HostObject*> (hostApplication)->queryInterface (reinterpret_cast<const char*> (id), &found) == 0;
        return answered ? static_cast<HostObject*> (found) : nullptr;
    }

protected:
    ~HostObject() = default;
};

} // namespace bgvl
