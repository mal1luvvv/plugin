#include "PluginProcessor.h"
#include "PluginEditor.h"

static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    l.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { "pitch", 1 }, "Pitch (semitones)", -12, 12, 0));
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "vol", 1 }, "Volume",
                                                        juce::NormalisableRange<float> (0.0f, 1.5f), 1.0f));
    l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "sens", 1 }, "Slice sensitivity",
                                                        juce::NormalisableRange<float> (0.0f, 1.0f), 0.5f));
    return l;
}

BeatSamplerProcessor::BeatSamplerProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", makeLayout())
{
    formats.registerBasicFormats();   // wav, aiff, flac, ogg, mp3
    loadSettings();
}
BeatSamplerProcessor::~BeatSamplerProcessor() { pool.removeAllJobs (true, 3000); }

void BeatSamplerProcessor::prepareToPlay (double sr, int block)
{
    currentSampleRate = sr;
    stretch.presetDefault (2, (float) sr);
    inBuf.setSize (2, block * 2);
}

void BeatSamplerProcessor::setStatus (const juce::String& s)
{
    { const juce::ScopedLock sl (lock); status = s; }
    juce::MessageManager::callAsync ([this] { sendChangeMessage(); });
}

// ---------------------------------------------------------------- paths / settings
juce::File BeatSamplerProcessor::workDir() const
{
    auto d = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("BeatSampler");
    d.createDirectory();
    return d;
}

void BeatSamplerProcessor::loadSettings()
{
    if (auto xml = juce::XmlDocument::parse (workDir().getChildFile ("settings.xml")))
    {
        auto y = xml->getStringAttribute ("ytdlp"), f = xml->getStringAttribute ("ffmpeg");
        if (y.isNotEmpty()) ytDlpPath = juce::File (y);
        if (f.isNotEmpty()) ffmpegPath = juce::File (f);
        formatIndex = juce::jlimit (0, 2, xml->getIntAttribute ("format", 0));
    }
}

void BeatSamplerProcessor::saveSettings()
{
    juce::XmlElement xml ("settings");
    xml.setAttribute ("ytdlp", ytDlpPath.getFullPathName());
    xml.setAttribute ("ffmpeg", ffmpegPath.getFullPathName());
    xml.setAttribute ("format", formatIndex);
    xml.writeTo (workDir().getChildFile ("settings.xml"));
}

juce::String BeatSamplerProcessor::findTool (const juce::String& name, const juce::File& custom) const
{
    if (custom.existsAsFile()) return custom.getFullPathName();
   #if JUCE_WINDOWS
    auto exe = name + ".exe";
   #else
    auto exe = name;
   #endif
    auto here = juce::File::getSpecialLocation (juce::File::currentApplicationFile).getParentDirectory().getChildFile (exe);
    if (here.existsAsFile()) return here.getFullPathName();
    auto inWork = workDir().getChildFile ("bin").getChildFile (exe);
    if (inWork.existsAsFile()) return inWork.getFullPathName();
    return exe;   // resolved through PATH
}

bool BeatSamplerProcessor::runProcess (const juce::StringArray& args, juce::String& output, int timeoutMs)
{
    juce::ChildProcess p;
    if (! p.start (args)) return false;
    output = p.readAllProcessOutput();
    p.waitForProcessToFinish (timeoutMs);
    return p.getExitCode() == 0;
}

// ---------------------------------------------------------------- history (url <TAB> path <TAB> title)
std::vector<HistoryItem> BeatSamplerProcessor::readHistory()
{
    const juce::ScopedLock sl (histLock);
    std::vector<HistoryItem> out;
    juce::StringArray lines;
    lines.addLines (workDir().getChildFile ("history.txt").loadFileAsString());
    for (auto& l : lines)
    {
        auto parts = juce::StringArray::fromTokens (l, "\t", "");
        if (parts.size() >= 3 && juce::File (parts[1]).existsAsFile())
            out.push_back ({ parts[0], parts[1], parts[2] });
    }
    return out;
}

std::vector<HistoryItem> BeatSamplerProcessor::getHistory() { return readHistory(); }

void BeatSamplerProcessor::addHistory (const juce::String& url, const juce::File& file, const juce::String& t)
{
    auto items = readHistory();
    juce::String keepUrl = url;
    for (auto it = items.begin(); it != items.end();)
    {
        if (it->path == file.getFullPathName()) { if (keepUrl.isEmpty()) keepUrl = it->url; it = items.erase (it); }
        else ++it;
    }
    items.insert (items.begin(), { keepUrl, file.getFullPathName(), t });
    if (items.size() > 50) items.resize (50);

    const juce::ScopedLock sl (histLock);
    juce::String txt;
    for (auto& h : items) txt << h.url << "\t" << h.path << "\t" << h.title.replaceCharacters ("\t\r\n", "   ") << "\n";
    workDir().getChildFile ("history.txt").replaceWithText (txt);
}

// ---------------------------------------------------------------- import
void BeatSamplerProcessor::importUrl (const juce::String& url)
{
    pool.addJob ([this, url]
    {
        // already downloaded before? load from disk
        for (auto& h : readHistory())
            if (h.url == url)
            {
                loadAndAnalyse (juce::File (h.path), h.title, url, "already in your library - loaded from disk.");
                return;
            }

        setStatus ("downloading...");
        auto ytdlp  = findTool ("yt-dlp", ytDlpPath);
        auto ffmpeg = findTool ("ffmpeg", ffmpegPath);
        auto outDir = workDir().getChildFile ("downloads");  outDir.createDirectory();

        juce::StringArray args { ytdlp, "--no-playlist", "-x" };
        if (formatIndex == 2) args.addArray ({ "--audio-format", "mp3", "--audio-quality", "0" });
        else args.addArray ({ "--audio-format", "wav", "--postprocessor-args",
                              juce::String ("ExtractAudio:-acodec ") + (formatIndex == 1 ? "pcm_s24le" : "pcm_s16le") });
        if (juce::File::isAbsolutePath (ffmpeg)) args.addArray ({ "--ffmpeg-location", ffmpeg });
        args.addArray ({ "-o", outDir.getChildFile ("%(title)s.%(ext)s").getFullPathName(),
                         "--print", "after_move:filepath", url });

        juce::String out;
        if (! runProcess (args, out) || out.trim().isEmpty())
        {
            setStatus ("download failed - check yt-dlp / ffmpeg in settings");
            return;
        }
        juce::File f (out.trim().fromLastOccurrenceOf ("\n", false, false).trim());
        if (! f.existsAsFile()) f = juce::File (out.trim().upToFirstOccurrenceOf ("\n", false, false).trim());
        if (! f.existsAsFile()) { setStatus ("download failed: file not found"); return; }
        loadAndAnalyse (f, f.getFileNameWithoutExtension(), url);
    });
}

void BeatSamplerProcessor::importFile (const juce::File& f)
{
    pool.addJob ([this, f]
    {
        auto ext = f.getFileExtension().toLowerCase();
        juce::File audio = f;
        if (ext == ".mp4" || ext == ".mov" || ext == ".mkv" || ext == ".webm" || ext == ".m4a" || ext == ".aac")
        {
            setStatus ("extracting audio...");
            auto ffmpeg = findTool ("ffmpeg", ffmpegPath);
            audio = workDir().getChildFile ("downloads").getChildFile (f.getFileNameWithoutExtension() + "_audio.wav");
            audio.getParentDirectory().createDirectory();
            juce::String out;
            if (! runProcess ({ ffmpeg, "-y", "-i", f.getFullPathName(), "-vn", "-acodec", "pcm_s16le", audio.getFullPathName() }, out))
            { setStatus ("ffmpeg failed - check ffmpeg in settings"); return; }
        }
        loadAndAnalyse (audio, f.getFileNameWithoutExtension());
    });
}

void BeatSamplerProcessor::loadAndAnalyse (const juce::File& file, const juce::String& displayTitle,
                                           const juce::String& url, const juce::String& doneStatus)
{
    setStatus ("analysing...");
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr) { setStatus ("unsupported or unreadable file"); return; }

    juce::AudioBuffer<float> raw ((int) juce::jmax (2u, reader->numChannels), (int) reader->lengthInSamples);
    reader->read (&raw, 0, (int) reader->lengthInSamples, 0, true, true);
    if (reader->numChannels == 1) raw.copyFrom (1, 0, raw, 0, 0, raw.getNumSamples());

    auto ext = file.getFileExtension().toLowerCase();
    juce::String fmt = ext.substring (1);
    if (ext == ".wav" || ext == ".flac") fmt << " " << (int) reader->bitsPerSample;

    juce::AudioBuffer<float> buf;
    const double ratio = reader->sampleRate / currentSampleRate;
    if (std::abs (ratio - 1.0) > 1e-6)
    {
        int outLen = (int) (raw.getNumSamples() / ratio);
        buf.setSize (2, outLen);
        for (int c = 0; c < 2; ++c)
        {
            juce::LagrangeInterpolator li;
            li.process (ratio, raw.getReadPointer (c), buf.getWritePointer (c), outLen);
        }
    }
    else { buf.setSize (2, raw.getNumSamples()); for (int c = 0; c < 2; ++c) buf.copyFrom (c, 0, raw, c, 0, raw.getNumSamples()); }

    auto mono = Analyzer::toMono (buf);
    AnalysisResult r = Analyzer::detectKey (mono, currentSampleRate);
    r.bpm = Analyzer::detectBpm (mono, currentSampleRate);
    auto sl = Analyzer::detectOnsets (mono, currentSampleRate, *apvts.getRawParameterValue ("sens"));

    addHistory (url, file, displayTitle);
    {
        const juce::ScopedLock lk (lock);
        playing = false;
        sample = std::move (buf);
        analysis = r; slices = sl; title = displayTitle; formatLabel = fmt;
        selA = selB = -1.f; undoStack.clear();
        status = doneStatus;
    }
    juce::MessageManager::callAsync ([this] { sendChangeMessage(); });
}

// ---------------------------------------------------------------- editing
std::pair<int,int> BeatSamplerProcessor::editRange() const
{
    const int n = sample.getNumSamples();
    if (selA >= 0.f && selB > selA)
    {
        int a = (int) (selA * n), b = (int) (selB * n);
        if (b - a > 256) return { a, b };
    }
    return { 0, n };
}

void BeatSamplerProcessor::pushUndo()
{
    juce::AudioBuffer<float> copy; copy.makeCopyOf (sample);
    undoStack.push_back (std::move (copy));
    if (undoStack.size() > 8) undoStack.erase (undoStack.begin());
}

void BeatSamplerProcessor::afterEdit (bool clearSelection)
{
    if (clearSelection) selA = selB = -1.f;
    slices = Analyzer::detectOnsets (Analyzer::toMono (sample), currentSampleRate, *apvts.getRawParameterValue ("sens"));
    sendChangeMessage();
}

void BeatSamplerProcessor::setSelection (float a, float b)
{
    const juce::ScopedLock lk (lock);
    if (a < 0.f) { selA = selB = -1.f; return; }
    selA = juce::jlimit (0.f, 1.f, a); selB = juce::jlimit (0.f, 1.f, b);
}

void BeatSamplerProcessor::reverseSample()
{
    const juce::ScopedLock lk (lock);
    if (sample.getNumSamples() == 0) return;
    pushUndo();
    auto [a, b] = editRange();
    for (int c = 0; c < sample.getNumChannels(); ++c)
    { auto* p = sample.getWritePointer (c); std::reverse (p + a, p + b); }
    afterEdit (false);
}

void BeatSamplerProcessor::fadeIn()
{
    const juce::ScopedLock lk (lock);
    if (sample.getNumSamples() == 0) return;
    pushUndo();
    auto [a, b] = editRange();
    sample.applyGainRamp (a, b - a, 0.f, 1.f);
    for (int c = 0; c < sample.getNumChannels(); ++c) { /* ramp applied to all channels above */ }
    afterEdit (false);
}

void BeatSamplerProcessor::fadeOut()
{
    const juce::ScopedLock lk (lock);
    if (sample.getNumSamples() == 0) return;
    pushUndo();
    auto [a, b] = editRange();
    sample.applyGainRamp (a, b - a, 1.f, 0.f);
    afterEdit (false);
}

void BeatSamplerProcessor::normaliseSample()
{
    const juce::ScopedLock lk (lock);
    if (sample.getNumSamples() == 0) return;
    float peak = sample.getMagnitude (0, sample.getNumSamples());
    if (peak < 1.0e-5f) return;
    pushUndo();
    sample.applyGain (0.97f / peak);
    afterEdit (false);
}

void BeatSamplerProcessor::trimSample()
{
    const juce::ScopedLock lk (lock);
    const int n = sample.getNumSamples();
    if (n == 0) return;
    int a = 0, b = n;
    if (selA >= 0.f && selB > selA) { auto r = editRange(); a = r.first; b = r.second; }
    else
    {
        // no selection: cut silence at both ends (below about -40 dB)
        auto mono = Analyzer::toMono (sample);
        while (a < n && std::abs (mono[(size_t) a]) < 0.01f) ++a;
        while (b > a && std::abs (mono[(size_t) b - 1]) < 0.01f) --b;
        a = juce::jmax (0, a - 256); b = juce::jmin (n, b + 256);
    }
    if (b - a < 512 || (a == 0 && b == n)) return;
    pushUndo();
    juce::AudioBuffer<float> cut (2, b - a);
    for (int c = 0; c < 2; ++c) cut.copyFrom (c, 0, sample, c, a, b - a);
    sample = std::move (cut);
    playing = false;
    afterEdit (true);
}

void BeatSamplerProcessor::undo()
{
    const juce::ScopedLock lk (lock);
    if (undoStack.empty()) return;
    sample = std::move (undoStack.back());
    undoStack.pop_back();
    playing = false;
    afterEdit (true);
}

void BeatSamplerProcessor::redetectSlices (float sensitivity)
{
    const juce::ScopedLock lk (lock);
    if (sample.getNumSamples() == 0) return;
    slices = Analyzer::detectOnsets (Analyzer::toMono (sample), currentSampleRate, sensitivity);
    sendChangeMessage();
}

void BeatSamplerProcessor::setPlaying (bool p)
{
    const juce::ScopedLock lk (lock);
    if (p)
    {
        readPos = (selA >= 0.f && selB > selA) ? editRange().first : 0;
        sliceMode = false;
    }
    playing = p;
}

// ---------------------------------------------------------------- export (pitch baked in)
juce::File BeatSamplerProcessor::renderToFile (bool slicesOnly, int sliceIndex)
{
    juce::AudioBuffer<float> src; std::vector<int> sl; juce::String name;
    { const juce::ScopedLock lk (lock); src.makeCopyOf (sample); sl = slices; name = title; }
    if (src.getNumSamples() == 0) return {};

    const int semis = (int) *apvts.getRawParameterValue ("pitch");
    auto dir = workDir().getChildFile ("export"); dir.createDirectory();
    auto pitchTag = semis == 0 ? juce::String() : (" [" + juce::String (semis > 0 ? "+" : "") + juce::String (semis) + "st]");
    const int bits = formatIndex == 1 ? 24 : 16;

    auto processRange = [&] (int a, int b, const juce::File& dest)
    {
        const int n = b - a;
        juce::AudioBuffer<float> out (2, n);
        if (semis == 0) { for (int c = 0; c < 2; ++c) out.copyFrom (c, 0, src, c, a, n); }
        else
        {
            signalsmith::stretch::SignalsmithStretch<float> st;
            st.presetDefault (2, (float) currentSampleRate);
            st.setTransposeSemitones ((float) semis);
            juce::AudioBuffer<float> in (2, n);
            for (int c = 0; c < 2; ++c) in.copyFrom (c, 0, src, c, a, n);
            st.process (in.getArrayOfReadPointers(), n, out.getArrayOfWritePointers(), n);
        }
        dest.deleteFile();
        std::unique_ptr<juce::FileOutputStream> fos (dest.createOutputStream());
        if (fos == nullptr) return;
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (fos.get(), currentSampleRate, 2, bits, {}, 0));
        if (w) { fos.release(); w->writeFromAudioSampleBuffer (out, 0, n); }
    };

    if (! slicesOnly)
    {
        auto f = dir.getChildFile (name + pitchTag + ".wav");
        processRange (0, src.getNumSamples(), f);
        return f;
    }

    auto sliceDir = dir.getChildFile (name + " slices"); sliceDir.createDirectory();
    int first = sliceIndex >= 0 ? sliceIndex : 0, last = sliceIndex >= 0 ? sliceIndex + 1 : (int) sl.size();
    juce::File lastFile = sliceDir;
    for (int i = first; i < last && i < (int) sl.size(); ++i)
    {
        int a = sl[(size_t) i], b = i + 1 < (int) sl.size() ? sl[(size_t) i + 1] : src.getNumSamples();
        if (b - a < 256) continue;
        lastFile = sliceDir.getChildFile (juce::String::formatted ("slice_%02d", i + 1) + pitchTag + ".wav");
        processRange (a, b, lastFile);
    }
    return sliceIndex >= 0 ? lastFile : sliceDir;
}

// ---------------------------------------------------------------- audio
void BeatSamplerProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals nd;
    buffer.clear();
    juce::ScopedTryLock tl (lock);
    if (! tl.isLocked() || sample.getNumSamples() == 0) return;

    const int total = sample.getNumSamples();
    int rp = readPos, ep = endPos;
    bool pl = playing, sm = sliceMode;

    for (const auto meta : midi)   // C1 (36) and up trigger slices
    {
        auto m = meta.getMessage();
        if (m.isNoteOn())
        {
            int i = m.getNoteNumber() - 36;
            if (i >= 0 && i < (int) slices.size())
            {
                rp = slices[(size_t) i];
                ep = i + 1 < (int) slices.size() ? slices[(size_t) i + 1] : total;
                sm = true; pl = true; stretch.reset();
            }
        }
    }
    if (! sm) ep = total;

    if (pl)
    {
        const int n = buffer.getNumSamples();
        if (inBuf.getNumSamples() < n) inBuf.setSize (2, n, false, false, true);
        inBuf.clear();
        const bool lp = loop;

        for (int i = 0; i < n; ++i)
        {
            if (rp >= ep)
            {
                if (lp && ! sm) rp = 0;
                else { pl = false; break; }
            }
            for (int c = 0; c < 2; ++c)
                inBuf.setSample (c, i, sample.getSample (c, rp));
            ++rp;
        }

        const int semis = (int) *apvts.getRawParameterValue ("pitch");
        const float vol = *apvts.getRawParameterValue ("vol");
        if (semis == 0)
            for (int c = 0; c < 2; ++c) buffer.copyFrom (c, 0, inBuf, c, 0, n);
        else
        {
            stretch.setTransposeSemitones ((float) semis);
            stretch.process (inBuf.getArrayOfReadPointers(), n, buffer.getArrayOfWritePointers(), n);
        }
        buffer.applyGain (vol);
    }

    readPos = rp; endPos = ep; playing = pl; sliceMode = sm;
    playhead = pl ? (float) rp / (float) total : -1.f;
}

void BeatSamplerProcessor::getStateInformation (juce::MemoryBlock& d)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary (*xml, d);
}
void BeatSamplerProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size)) apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* BeatSamplerProcessor::createEditor() { return new BeatSamplerEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new BeatSamplerProcessor(); }
