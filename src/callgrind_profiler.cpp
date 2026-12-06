#include "callgrind_profiler.h"

#include "executable.h"

#include <iterator>
#include <fstream>

namespace imp_sim
{

CallgrindProfiler::CallgrindProfiler(const Executable& executable, const std::filesystem::path& filename)
    : m_filename(filename)
    , m_executableFilename(executable.filename())
{
    m_addressInfos.reserve(16 * 1024 * 1024 / 4);

    auto symbols = executable.symbols();

    int functionIndex = -1;
    auto it = symbols.begin();
    for (std::uint32_t address = 0; address != 16 * 1024 * 1024; address += 4)
    {
        if (it != symbols.end() && address >= it->first)
        {
            functionIndex = static_cast<int>(m_functions.size());
            m_functions.emplace_back(it->second);

            ++it;
        }

        m_addressInfos.emplace_back(functionIndex);
    }
}

CallgrindProfiler::~CallgrindProfiler()
{
    dump();
}

void CallgrindProfiler::postInstruction(std::uint32_t pc, std::uint32_t instr, unsigned long long int cycles, bool interrupt)
{
    if (interrupt)
    {
        m_interrupted = true;
        m_interruptContext.callStack.clear();
    }

    Context* context = m_interrupted ? &m_interruptContext : &m_context;

    auto elapsedCycles = cycles - m_currentCycles;

    auto& addressInfo = m_addressInfos.at(pc / 4);
    addressInfo.cost.instructions++;
    addressInfo.cost.cycles += elapsedCycles;

    if (pc != 0 && (addressInfo.functionIndex != context->prevFunctionIndex || pc != context->prevPc + 4))
    {
        // We switched function or jumped
        auto& prevAddressInfo = m_addressInfos.at(context->prevPc / 4);
        auto prevInstr = context->prevInstr;
        auto opcode = prevInstr & 0x7F;
        JumpType jumpType = JumpType::Unknown;
        if (opcode == 0x63) // BRANCH
        {
            jumpType = JumpType::Branch;
        }
        else if (opcode == 0x6F) // JAL
        {
            auto rd = (prevInstr >> 7) & 0x1F;
            if (rd == 0)
            {
                jumpType = JumpType::Jump;
            }
            else if (rd == 1 || rd == 5)
            {
                // ABI compliant call
                jumpType = JumpType::Call;
            }
            else
            {
                jumpType = JumpType::Call;
            }
        }
        else if (opcode == 0x67) // JALR
        {
            auto rd = (prevInstr >> 7) & 0x1F;
            auto rs1 = (prevInstr >> 15) & 0x1F;
            auto imm = (prevInstr >> 20) & 0xFFF;
            if (rd == 0 && imm == 0 && (rs1 == 1 || rs1 == 5))
            {
                // ABI compliant return
                jumpType = JumpType::Return;
            }
            else if (rd == 0)
            {
                // Jump
                jumpType = JumpType::Jump;
            }
            else if (rd == 1 || rd == 5)
            {
                // ABI complaint call
                jumpType = JumpType::Call;
            }
            else
            {
                jumpType = JumpType::Call;
            }
        }
        else
        {
            jumpType = JumpType::Jump;
        }

        if (jumpType == JumpType::Return)
        {
            unwindStack(*context, pc);
        }
        else
        {
            if (addressInfo.functionIndex != context->prevFunctionIndex)
            {
                // It might have been a jump, but we crossed functions, so we treat it as a tail call
                jumpType = JumpType::Call;
            }       

            int jumpIndex = prevAddressInfo.jumpIndex;
            while (jumpIndex != -1)
            {
                auto& jump = m_jumps.at(jumpIndex);
                if (jump.type == jumpType && jump.pc == pc)
                {
                    break;
                }
                jumpIndex = jump.nextJumpIndex;
            }

            if (jumpIndex == -1)
            {
                jumpIndex = static_cast<int>(m_jumps.size());
                m_jumps.emplace_back(jumpType, pc, prevAddressInfo.jumpIndex);
                prevAddressInfo.jumpIndex = jumpIndex;
            }
            else
            {
                m_jumps.at(jumpIndex).count++;
            }

            if (jumpType == JumpType::Call)
            {
                context->callStack.emplace_back(context->prevPc + 4, elapsedCycles, jumpIndex);
            }
        }
    }

    if (!context->callStack.empty())
    {
        // Just account usage
        context->callStack.back().cost.instructions++;
        context->callStack.back().cost.cycles += elapsedCycles;
    }

    context->prevPc = pc;
    context->prevInstr = instr;
    context->prevFunctionIndex = addressInfo.functionIndex;
    m_currentCycles = cycles;

    if (instr == 0x30200073) // MRET
    {
        unwindStack(m_interruptContext, 0);
        m_interrupted = false;
    }
}

void CallgrindProfiler::unwindStack(Context& context, std::uint32_t pc)
{
    while (!context.callStack.empty())
    {
        auto call = context.callStack.back();
        auto& jump = m_jumps.at(call.jumpIndex);
        jump.cost.instructions += call.cost.instructions;
        jump.cost.cycles += call.cost.cycles;

        context.callStack.pop_back();
        if (!context.callStack.empty())
        {
            context.callStack.back().cost.instructions += call.cost.instructions;
            context.callStack.back().cost.cycles += call.cost.cycles;
        }

        if (call.pc == pc)
        {
            break;
        }
    }
}

void CallgrindProfiler::dump()
{
    unwindStack(m_context, 0);
    unwindStack(m_interruptContext, 0);

    std::ofstream file;
    file.open(m_filename, std::ofstream::out | std::ofstream::trunc);
    if (!file.good())
    {
        return;
    }

    auto f = std::ostream_iterator<char>(file);

    std::format_to(f,
        "# callgrind format\n"
        "positions: instr\n"
        "events: Cycles Instructions\n"
        "\n"
        "ob={}\n", m_executableFilename.string());

    int currentFunctionIndex = -1;
    for (std::size_t i = 0; i != m_addressInfos.size(); ++i)
    {
        const auto& addressInfo = m_addressInfos.at(i);
        if (addressInfo.cost.instructions == 0)
        {
            continue;
        }

        if (addressInfo.functionIndex != currentFunctionIndex)
        {
            if (addressInfo.functionIndex != -1)
            {
                std::format_to(f, "fn={}\n", m_functions.at(addressInfo.functionIndex));
            }

            currentFunctionIndex = addressInfo.functionIndex;
        }

        auto pc = static_cast<std::uint32_t>(i * 4);

        std::format_to(f, "0x{:06X} {} {}\n", pc, addressInfo.cost.cycles, addressInfo.cost.instructions);

        bool addDummy = false;
        auto jumpIndex = addressInfo.jumpIndex;
        while (jumpIndex != -1)
        {
            const auto& jump = m_jumps.at(jumpIndex);

            if (jump.type == JumpType::Call)
            {
                auto calledFunctionIndex = m_addressInfos.at(jump.pc / 4).functionIndex;
                std::format_to(f,
                    "cfn={}\n"
                    "calls={} 0x{:06X}\n"
                    "0x{:06X} {} {}\n",
                    m_functions.at(calledFunctionIndex),
                    jump.count,
                    jump.pc,
                    pc,
                    jump.cost.cycles,
                    jump.cost.instructions);
                addDummy = true;
            }
            else if (jump.type == JumpType::Jump)
            {
                std::format_to(f, "jump={} 0x{:06X}\n", jump.count, jump.pc);
                addDummy = true;
            }
            else if (jump.type == JumpType::Branch)
            {
                std::format_to(f, "jcnd={}/{} 0x{:06X}\n", jump.count, addressInfo.cost.instructions, jump.pc);
                addDummy = true;
            }

            jumpIndex = jump.nextJumpIndex;
        }

        if (addDummy)
        {
            std::format_to(f, "0x{:06X}\n", pc);
        }
    }
}

} // namespace imp_sim
