#pragma once

#include "instruction_hook.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <vector>

namespace imp_sim
{

class Executable;

class CallgrindProfiler : public InstructionHook
{
public:
    CallgrindProfiler(const Executable& executable, const std::filesystem::path& filename);
    ~CallgrindProfiler();

    void postInstruction(std::uint32_t pc, std::uint32_t instr, unsigned long long int cycles, bool interrupt) override;

    void dump();

private:
    struct Cost
    {
        unsigned long long int instructions = 0;
        unsigned long long int cycles = 0;

        constexpr Cost() noexcept = default;

        constexpr explicit Cost(unsigned long long int cycles) noexcept
            : instructions(1)
            , cycles(cycles)
        {
        }
    };
    enum class JumpType
    {
        Unknown,
        Call,
        Jump,
        Branch,
        Return
    };
    struct Jump
    {
        JumpType type;
        std::uint32_t pc = 0;
        int nextJumpIndex = -1;
        unsigned long long int count = 1;
        Cost cost;

        constexpr Jump(JumpType type, std::uint32_t pc, int nextJumpIndex = -1) noexcept
            : type(type)
            , pc(pc)
            , nextJumpIndex(nextJumpIndex)
        {
        }
    };
    struct AddressInfo
    {
        int functionIndex;
        int jumpIndex = -1;
        Cost cost;

        constexpr explicit AddressInfo(int functionIndex) noexcept
            : functionIndex(functionIndex)
        {
        }
    };
    struct Call
    {
        std::uint32_t pc;
        int jumpIndex;
        Cost cost;

        constexpr Call(std::uint32_t pc, unsigned long long int cycles, int jumpIndex) noexcept
            : pc(pc)
            , jumpIndex(jumpIndex)
            , cost(cycles)
        {
        }
    };
    struct Context
    {
        std::uint32_t prevPc = 0;
        std::uint32_t prevInstr = 0;
        int prevFunctionIndex = -1;
        std::vector<Call> callStack;
    };

    void unwindStack(Context& context, std::uint32_t pc);

    std::vector<AddressInfo> m_addressInfos;
    std::vector<Jump> m_jumps;
    std::vector<std::string> m_functions;

    Context m_context;
    Context m_interruptContext;
    unsigned long long int m_currentCycles = 0;
    bool m_interrupted = false;
    std::filesystem::path m_filename;
    std::filesystem::path m_executableFilename;
};

} // namespace imp_sim
