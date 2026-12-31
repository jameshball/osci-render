#pragma once

#include "../model/AssetKinds.h"
#include "../model/Document.h"

namespace motion {
// Why a file with no lines in it can't be a source.
inline constexpr const char* nothingToDraw = "The source contains no drawable geometry.";
// Prepares a source from its file data: drawn frames or audio. Runs on
// an import thread; `cancel` stops it and `progress` reports 0..1.
juce::Result decodeAsset(Asset& asset, const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr, const juce::File& videoDecoder = {});
// One that couldn't be prepared as its project opened: kept all the same,
// silent and drawing nothing, so neither it nor its clips are lost.
void keepUnprepared(Asset& asset, const juce::String& why);
// A lyric or subtitle file's contents made a source's: kept in the plain form
// (see TimedTextFiles.h), centred and wrapped unless its settings say. How many
// lines had no time to read goes in `unread`.
juce::Result lyricsFromFile(Asset& asset, int* unread = nullptr);
// Lyrics or subtitles in the plain form, set in their font and drawn: what
// decodeAsset does with them.
juce::Result prepareLyrics(Asset& asset, const std::atomic<bool>* cancel, std::atomic<double>* progress);
// Gives decoded lyrics' lines other times, or leaves some out. Quick enough
// for a drag: no letter is set again.
juce::Result arrangeLyrics(Asset& asset, const ArrangedLines& arranged);
}
