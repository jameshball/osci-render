#pragma once

#include <JuceHeader.h>

namespace motion::search {
// Searches that came to nothing, kept on this computer only (nothing reads
// it but the person who opens it): what was typed, how many results it found
// and how many of them could run, and what the person did next within half
// a minute. It says which words people expect that the app doesn't know.
// One JSON object a line, the newest last, at most `mostEntries` of them.
class MissLog {
public:
    static constexpr int mostEntries = 500;
    static constexpr double followSeconds = 30.0;

    void setFile(juce::File next) { file = std::move(next); }
    const juce::File& getFile() const { return file; }

    // `query` found `results` entries, `runnable` of them able to run, and
    // nothing was run from it.
    void missed(const juce::String& query, int results, int runnable, juce::Time when) {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("time", when.toISO8601(true));
        entry->setProperty("query", query.trim());
        entry->setProperty("results", results);
        entry->setProperty("runnable", runnable);
        auto lines = read();
        lines.add(juce::JSON::toString(juce::var(entry), true));
        write(lines);
        pendingSince = when;
    }

    // `what` was done (`how`: from search, or an edit) at `when`: the next
    // step after the last miss, written beside it when soon enough.
    void followed(const juce::String& what, const juce::String& how, juce::Time when) {
        if (!waiting(when)) {
            return;
        }
        const auto since = (when - pendingSince).inSeconds();
        pendingSince = {};
        auto lines = read();
        if (lines.isEmpty()) {
            return;
        }
        auto last = juce::JSON::parse(lines[lines.size() - 1]);
        auto* entry = last.getDynamicObject();
        if (entry == nullptr) {
            return;
        }
        entry->setProperty("next", what);
        entry->setProperty("nextFrom", how);
        entry->setProperty("after", juce::roundToInt(since * 10.0) / 10.0);
        lines.set(lines.size() - 1, juce::JSON::toString(last, true));
        write(lines);
    }

    // Whether a miss is waiting to hear what came next, at `now`.
    bool waiting(juce::Time now) const {
        return pendingSince.toMilliseconds() != 0 && (now - pendingSince).inSeconds() <= followSeconds;
    }

    // The entries, oldest first.
    juce::StringArray read() const {
        juce::StringArray lines;
        if (file.existsAsFile()) {
            lines.addLines(file.loadFileAsString());
            lines.removeEmptyStrings();
        }
        return lines;
    }

private:
    void write(juce::StringArray lines) const {
        if (file == juce::File()) {
            return;
        }
        lines.removeRange(0, lines.size() - mostEntries);
        file.getParentDirectory().createDirectory();
        file.replaceWithText(lines.joinIntoString("\n") + "\n");
    }

    juce::File file;
    juce::Time pendingSince;
};
}
