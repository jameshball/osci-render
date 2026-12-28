#include <JuceHeader.h>
#include <osci_render_core/concurrency/osci_WriteProcess.h>
#include "../Source/visualiser/OfflineFrameWriter.h"
#include <atomic>
#include <thread>

namespace {

class WriteProcessTests final : public juce::UnitTest {
public:
    WriteProcessTests() : juce::UnitTest("WriteProcess", "Recording") {}

    // A reader's whole frame: Windows starts PowerShell to read it, which
    // can take several seconds on a slow or busy machine.
    static constexpr int readerTimeoutMs = 30000;

    void runTest() override {
        std::vector<unsigned char> frame(2 * 1024 * 1024);
        for (size_t i = 0; i < frame.size(); ++i) {
            frame[i] = static_cast<unsigned char>(i);
        }

        beginTest("Complete writes preserve binary bytes and flush on close");
        juce::TemporaryFile output;
        osci::WriteProcess process;
        const bool started = process.start(readerCommand(output.getFile()));
        expect(started);
        if (started) {
            expectEquals(process.write(frame.data(), frame.size(), readerTimeoutMs), frame.size());
            expect(process.close());
            juce::MemoryBlock result;
            expect(output.getFile().loadFileAsData(result));
            expectEquals(result.getSize(), frame.size());
            expect(result == juce::MemoryBlock(frame.data(), frame.size()));
            expect(!process.isRunning());
        }

        beginTest("A child that consumes the frame but fails finalization reports failure");
        expect(process.start(readerCommand(output.getFile()) + " && " + exitCommand(1)));
        expectEquals(process.write(frame.data(), frame.size(), readerTimeoutMs), frame.size());
        expect(!process.close());
        expect(!process.isRunning());
        expect(process.close());

        beginTest("A non-reading child times out without retaining the frame or writer");
        for (int attempt = 0; attempt < 2; ++attempt) {
            expect(process.start(nonReadingCommand()));
            const auto before = juce::Time::getMillisecondCounterHiRes();
            expectEquals(process.write(frame.data(), frame.size(), 50), size_t(0));
            expect(juce::Time::getMillisecondCounterHiRes() - before < 1500.0);
            expect(!process.isRunning());
        }

        beginTest("Early child exit reports a broken pipe without changing SIGPIPE policy");
#if !JUCE_WINDOWS
        struct sigaction previous {};
        sigaction(SIGPIPE, nullptr, &previous);
#endif
        expect(process.start(exitCommand()));
        expectEquals(process.write(frame.data(), frame.size(), 2000), size_t(0));
        expect(!process.isRunning());
#if !JUCE_WINDOWS
        struct sigaction current {};
        sigaction(SIGPIPE, nullptr, &current);
        expect(current.sa_handler == previous.sa_handler);
#endif

        beginTest("A child that has gone ends nothing else, whatever other threads there are");
        {
            // macOS sends a broken pipe's signal to any thread that will take it.
            std::atomic<bool> done {false};
            std::vector<std::thread> others;
            for (int index = 0; index < 4; ++index) { others.emplace_back([&done] { while (!done.load()) { juce::Thread::sleep(1); } }); }
            for (int attempt = 0; attempt < 10; ++attempt) {
                expect(process.start(exitCommand()));
                std::thread([&] { expectEquals(process.write(frame.data(), frame.size(), 2000), size_t(0)); }).join();
            }
            done.store(true);
            for (auto& other : others) { other.join(); }
        }

        beginTest("Frames handed over from another thread arrive in order, one drawn again included");
        {
            expect(process.start(readerCommand(output.getFile())));
            juce::MemoryBlock expected;
            OfflineFrameWriter writer(process, readerTimeoutMs);
            std::vector<unsigned char> drawn;
            for (int index = 0; index < 9; ++index) {
                // A size of its own each time, so a frame used again must be filled again.
                drawn.assign(static_cast<std::size_t>(200000 + index * 1000), static_cast<unsigned char>(index));
                expected.append(drawn.data(), drawn.size());
                if (index == 4) { expected.append(drawn.data(), drawn.size()); }
                expect(writer.give(drawn));
                if (index == 4) {
                    drawn.clear();
                    expect(writer.give(drawn));
                }
            }
            const auto [written, whole] = writer.finish(true);
            expect(whole && written == 10);
            expect(process.close(readerTimeoutMs));
            juce::MemoryBlock result;
            expect(output.getFile().loadFileAsData(result));
            expect(result == expected);
        }

        beginTest("When the child goes, handing over stops and says so");
        {
            expect(process.start(exitCommand()));
            OfflineFrameWriter writer(process, 2000);
            bool taken = true;
            for (int index = 0; index < 20 && taken; ++index) {
                std::vector<unsigned char> drawn(frame);
                taken = writer.give(drawn);
            }
            expect(!taken && !writer.finish(true).second);
        }

        beginTest("Shutdown bounds a child that does not exit on EOF");
        expect(process.start(nonReadingCommand()));
        const auto before = juce::Time::getMillisecondCounterHiRes();
        expect(!process.close(50));
        expect(juce::Time::getMillisecondCounterHiRes() - before < 1500.0);
        expect(!process.isRunning());
        expect(process.close(0));

        beginTest("Closing without a limit waits for a child that finishes slowly after EOF");
        expect(process.start(slowFinishCommand()));
        const auto slowStart = juce::Time::getMillisecondCounterHiRes();
        expect(process.close(-1));
        expect(juce::Time::getMillisecondCounterHiRes() - slowStart >= 900.0);
        expect(!process.isRunning());

        beginTest("Closing without a limit stops the child once asked to abort");
        expect(process.start(nonReadingCommand()));
        const auto abortStart = juce::Time::getMillisecondCounterHiRes();
        expect(!process.close(-1, [abortStart] { return juce::Time::getMillisecondCounterHiRes() - abortStart > 100.0; }));
        expect(juce::Time::getMillisecondCounterHiRes() - abortStart < 1500.0);
        expect(!process.isRunning());

#if JUCE_WINDOWS
        beginTest("A GUI host without console handles can launch a writer");
        const auto savedOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        const auto savedError = GetStdHandle(STD_ERROR_HANDLE);
        SetStdHandle(STD_OUTPUT_HANDLE, nullptr);
        SetStdHandle(STD_ERROR_HANDLE, INVALID_HANDLE_VALUE);
        const bool guiStarted = process.start(readerCommand(output.getFile()));
        SetStdHandle(STD_OUTPUT_HANDLE, savedOutput);
        SetStdHandle(STD_ERROR_HANDLE, savedError);
        expect(guiStarted);
        expectEquals(process.write(frame.data(), frame.size(), readerTimeoutMs), frame.size());
        expect(process.close());
        expectEquals(output.getFile().getSize(), static_cast<juce::int64>(frame.size()));
#endif

        beginTest("The writer can restart after cancellation");
        expect(process.start(readerCommand(output.getFile())));
        expectEquals(process.write(frame.data(), frame.size(), readerTimeoutMs), frame.size());
        expect(process.close());
        expectEquals(output.getFile().getSize(), static_cast<juce::int64>(frame.size()));
    }

private:
    static juce::String readerCommand(const juce::File& file) {
#if JUCE_WINDOWS
        return "powershell -NoProfile -NonInteractive -Command \"$s = [Console]::OpenStandardInput(); "
               "$f = [IO.File]::Create('" + file.getFullPathName().replace("'", "''")
            + "'); $s.CopyTo($f); $f.Dispose()\"";
#else
        return "cat > '" + file.getFullPathName().replace("'", "'\\''") + "'";
#endif
    }

    static juce::String nonReadingCommand() {
#if JUCE_WINDOWS
        return "ping -n 31 127.0.0.1 > nul";
#else
        return "sleep 30 & wait";
#endif
    }

    // Reads to EOF, then keeps working for about 1.5 s before exiting cleanly.
    static juce::String slowFinishCommand() {
#if JUCE_WINDOWS
        return "more > nul & ping -n 3 127.0.0.1 > nul";
#else
        return "cat > /dev/null; sleep 1.5";
#endif
    }

    static juce::String exitCommand(int code = 0) {
#if JUCE_WINDOWS
        return "exit /b " + juce::String(code);
#else
        return "exit " + juce::String(code);
#endif
    }
};

static WriteProcessTests writeProcessTests;

} // namespace
