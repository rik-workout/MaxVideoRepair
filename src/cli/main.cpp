// The console version: for checking the core on real files, for automated tests and for scripts.
#include <cstdio>
#include <iostream>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "../core/repair.h"
#include "../core/update.h"
#include "../version.h"

using namespace mr;

namespace {

void printMovie(const MovieInfo& m) {
    printf("File: %s (%s)\n", pathUtf8(m.path.filename()).c_str(), humanSize(m.fileSize).c_str());
    printf("  state: %s%s\n", m.healthy ? "healthy" : "broken", m.problem.empty() ? "" : (": " + m.problem).c_str());
    printf("  layout: %s, brand %s, data at %llu\n", m.topLayout.c_str(), m.brand.c_str(), (unsigned long long)m.mediaStart);
    if (!m.writer.empty()) printf("  writer: %s\n", m.writer.c_str());
    for (const auto& t : m.tracks) {
        if (t.isVideo) {
            printf("  video %s %dx%d, frames %u, %.1f s, rate %s, B-frames %s\n", t.fourcc.c_str(), t.video.width, t.video.height,
                   t.sampleCount, t.seconds(), t.cfr() ? "constant" : "variable", t.hasCtts ? "yes" : "no");
            if (t.steadyFps > 0 || t.interleaveFps > 0) printf("    steady %.3f fps, by the sound %.3f fps\n", t.steadyFps, t.interleaveFps);
        } else {
            printf("  audio %s %d Hz, %d ch, frames %u\n", t.fourcc.c_str(), t.audioRate, t.audioChannels, t.sampleCount);
        }
    }
    const auto& i = m.inband;
    printf("  in data: x264=[%s] lavc=[%s] slices=%d delimiters=%d audio_first=%d sps_in_stream=%d\n", i.x264Version.c_str(), i.lavc.c_str(),
           i.slicesPerFrame, int(i.usesAud), int(i.startsWithAudio), int(i.hasInbandSps));
}

std::vector<MoviePtr> collectReferences(const std::vector<std::wstring>& roots) {
    std::vector<MoviePtr> out;
    for (const auto& root : roots) {
        std::error_code ec;
        fs::path rp(root);
        if (fs::is_directory(rp, ec)) {
            for (auto it = fs::recursive_directory_iterator(rp, fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                if (!it->is_regular_file(ec)) continue;
                auto ext = it->path().extension().wstring();
                for (auto& c : ext) c = wchar_t(towlower(c));
                if (ext != L".mp4" && ext != L".mov" && ext != L".m4v") continue;
                auto m = std::make_shared<MovieInfo>(probeMovie(it->path()));
                if (m->healthy) out.push_back(m);
            }
        } else {
            auto m = std::make_shared<MovieInfo>(probeMovie(rp));
            if (m->healthy) out.push_back(m);
        }
    }
    return out;
}

int runUpdate(bool install) {
    std::atomic<bool> cancel{false};
    ReleaseInfo release;
    UpdateResult r = fetchLatestRelease(release, &cancel);
    if (!r.ok()) {
        printf("%s\n", updateErrorText(r).c_str());
        return 1;
    }
    printf("Installed: %s, latest: %s\n", MR_VERSION_STRING, release.version.c_str());
    if (compareVersions(release.version, MR_VERSION_STRING) <= 0) {
        printf("%s\n", tr(S::UpdUpToDate));
        return 0;
    }
    if (!install) return 0;
    fs::path archive;
    r = downloadRelease(release, archive, nullptr, &cancel);
    if (r.ok()) r = installRelease(archive, release.version);
    cleanupTempDirectory();
    if (!r.ok()) {
        printf("%s\n", updateErrorText(r).c_str());
        return 1;
    }
    printf("%s\n", trf(S::UpdReady, release.version.c_str()).c_str());
    return 0;
}

void printUsage() {
    printf("Max Video Repair %s - maxvideorepair-cli\n\n"
           "Usage:\n"
           "  maxvideorepair-cli repair <broken file> -o <folder> <sample or folder>...\n"
           "  maxvideorepair-cli match <broken file> <sample or folder>...\n"
           "  maxvideorepair-cli probe <file>...\n"
           "  maxvideorepair-cli update [--check]\n"
           "  maxvideorepair-cli --version\n\n"
           "Exit codes: 0 repaired, 1 failed, 2 wrong arguments.\n"
           "The MAXVIDEOREPAIR_LANG environment variable selects the language of messages (en, ru, de, ...).\n",
           MR_VERSION_STRING);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    // A portable program often sits in a downloads folder: libraries are loaded only from the system folder.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetConsoleOutputCP(CP_UTF8);
    wchar_t lang[16] = {};
    if (GetEnvironmentVariableW(L"MAXVIDEOREPAIR_LANG", lang, 16) > 0) setLanguage(toUtf8(lang));

    if (argc >= 2 && (std::wstring(argv[1]) == L"--version" || std::wstring(argv[1]) == L"-v")) {
        printf("Max Video Repair %s\n", MR_VERSION_STRING);
        return 0;
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"update") {
        return runUpdate(!(argc >= 3 && std::wstring(argv[2]) == L"--check"));
    }
    if (argc < 3) {
        printUsage();
        return 2;
    }
    std::wstring cmd = argv[1];
    if (cmd == L"signature") {
        // Diagnostics: the signature state of a file, the same check the update uses.
        std::string signer;
        const SignatureState state = checkSignature(argv[2], &signer);
        printf("%s %s\n", state == SignatureState::Valid ? "valid" : state == SignatureState::Invalid ? "invalid" : "unsigned", signer.c_str());
        return 0;
    }
    if (cmd == L"keepawake") {
        // For long checks from scripts: keeps the computer awake for the given number of seconds.
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
        Sleep(DWORD(_wtoi(argv[2])) * 1000);
        return 0;
    }
    if (cmd == L"scan" && argc >= 4) {
        // Diagnostics: a detailed walk through a file with a sample's settings. scan <file> <sample> [offset] [frames]
        MovieInfo m = probeMovie(argv[2]);
        MovieInfo ref = probeMovie(argv[3]);
        const TrackInfo* rv = ref.videoTrack();
        if (!rv) return 1;
        FileView f;
        f.open(argv[2]);
        ScanParams sp;
        sp.video = rv;
        sp.audio = ref.audioTrack();
        setSampleTraits(sp, ref);
        sp.start = argc > 4 ? m.mediaStart + _wcstoui64(argv[4], nullptr, 10) : m.mediaStart;
        sp.end = m.mediaEnd ? m.mediaEnd : m.fileSize;
        sp.maxFrames = argc > 5 ? u32(_wtoi(argv[5])) : 0;
        ScanResult s = scanMedia(f, sp, nullptr);
        // To compare with the real frame boundaries: MR_DUMP=<file> writes all frames found.
        wchar_t dumpPath[MAX_PATH * 2] = {};
        if (GetEnvironmentVariableW(L"MR_DUMP", dumpPath, MAX_PATH * 2) > 0) {
            if (FILE* d = _wfopen(dumpPath, L"w")) {
                for (const auto& v : s.video) fprintf(d, "v %llu %u\n", (unsigned long long)v.offset, v.size);
                for (const auto& a : s.audio) fprintf(d, "a %llu %u\n", (unsigned long long)a.offset, a.size);
                fclose(d);
            }
        }
        u64 span = s.lastEnd > sp.start ? s.lastEnd - sp.start : 1;
        u64 keys = 0, vb = 0, ab = 0;
        for (const auto& v : s.video) {
            keys += v.key;
            vb += v.size;
        }
        for (const auto& a : s.audio) ab += a.size;
        printf("start %llu, end %llu, walked %llu\n", (unsigned long long)sp.start, (unsigned long long)s.lastEnd, (unsigned long long)span);
        printf("frames %zu (keyframes %llu, %llu bytes), audio %zu (%llu bytes)\n", s.video.size(), (unsigned long long)keys, (unsigned long long)vb, s.audio.size(), (unsigned long long)ab);
        printf("recognized %llu = %.2f%%, skipped %llu, searches %u, tail %llu, before start %llu\n", (unsigned long long)s.recognizedBytes, s.coverage(span) * 100,
               (unsigned long long)s.skippedBytes, s.resyncs, (unsigned long long)s.tailBytes, (unsigned long long)s.leadBytes);
        printf("slices: good %u, bad %u; frame numbers: in order %u, jumps %u\n", s.goodSlices, s.badSlices, s.frameNumOk, s.frameNumBreaks);
        u32 biggest = 0;
        for (const auto& v : s.video) biggest = std::max(biggest, v.size);
        printf("biggest frame %u bytes\n", biggest);
        TimelineResult tl = computeTimeline(s, *rv, ref.audioTrack());
        double gapSec = 0;
        for (const auto& g : tl.audioGaps) gapSec += ref.audioTrack() ? double(g.second) / ref.audioTrack()->timescale : 0.0;
        printf("rate %.3f fps %s; audio gaps %zu, total %.2f s\n", tl.fps, tl.constantRate ? "constant" : "variable", tl.audioGaps.size(), gapSec);
        for (const auto& g : s.gaps) {
            size_t got = 0;
            const u8* d = f.at(g.first, 16, &got);
            printf("gap @%llu length %llu, bytes:", (unsigned long long)g.first, (unsigned long long)g.second);
            for (size_t i = 0; d && i < got; ++i) printf(" %02x", d[i]);
            d = f.at(g.first + g.second, 16, &got);
            printf(" | after:");
            for (size_t i = 0; d && i < got; ++i) printf(" %02x", d[i]);
            size_t before = 0;
            for (const auto& v : s.video) {
                if (v.offset < g.first) ++before;
            }
            if (before) {
                const auto& pv = s.video[before - 1];
                printf(" | frame before it @%llu size %u", (unsigned long long)pv.offset, pv.size);
            }
            printf("\n");
        }
        return 0;
    }
    if (cmd == L"aactest" && argc >= 4) {
        // Diagnostics: compares AAC frame parsing with real boundaries from a list of "offset size".
        MovieInfo m = probeMovie(argv[2]);
        const TrackInfo* a = m.audioTrack();
        if (!a) return 1;
        printf("AAC: type %d, rate index %d, channels %d\n", a->aac.objectType, a->aac.srIndex, a->aac.channels);
        FILE* lst = _wfopen(argv[3], L"r");
        if (!lst) return 1;
        FileView f;
        f.open(argv[2]);
        unsigned long long off;
        unsigned sz;
        u64 total = 0, good = 0, zero = 0, other = 0;
        int shown = 0;
        while (fscanf(lst, "%llu %u", &off, &sz) == 2) {
            size_t got = 0;
            const u8* d = f.at(off, 8192, &got);
            size_t l = d ? aacFrameLength(d, got, a->aac) : 0;
            ++total;
            if (l == sz) ++good;
            else if (l == 0) ++zero;
            else ++other;
            if (l != sz && shown < 12) {
                ++shown;
                printf("  frame %llu: size %u, parsed %zu, bytes:", (unsigned long long)total - 1, sz, l);
                for (int i = 0; i < 12 && size_t(i) < got; ++i) printf(" %02x", d[i]);
                printf(" ... tail:");
                for (unsigned i = sz > 8 ? sz - 8 : 0; i < sz && i < got; ++i) printf(" %02x", d[i]);
                printf("\n");
            }
        }
        fclose(lst);
        printf("Total %llu, good %llu, refused %llu, other length %llu\n", (unsigned long long)total, (unsigned long long)good, (unsigned long long)zero, (unsigned long long)other);
        return 0;
    }
    if (cmd == L"probe") {
        for (int i = 2; i < argc; ++i) printMovie(probeMovie(argv[i]));
        cleanupTempDirectory();
        return 0;
    }
    if (cmd != L"match" && cmd != L"repair") {
        printUsage();
        return 2;
    }
    MovieInfo broken = probeMovie(argv[2]);
    printMovie(broken);
    fs::path outDir;
    std::vector<std::wstring> roots;
    for (int i = 3; i < argc; ++i) {
        if (std::wstring(argv[i]) == L"-o" && i + 1 < argc) {
            outDir = argv[++i];
        } else {
            roots.emplace_back(argv[i]);
        }
    }
    auto refs = collectReferences(roots);
    printf("Healthy samples: %zu\n", refs.size());

    if (cmd == L"match") {
        auto cands = rankCandidates(broken, refs, nullptr);
        std::vector<u64> seen;
        int shown = 0;
        for (const auto& c : cands) {
            if (std::find(seen.begin(), seen.end(), c.groupKey) != seen.end()) continue;
            seen.push_back(c.groupKey);
            const auto* v = c.reference->videoTrack();
            printf("%3d  group %016llx  %dx%d x264=[%s] slices=%d  %s\n", c.metaScore, (unsigned long long)c.groupKey, v ? v->video.width : 0,
                   v ? v->video.height : 0, c.reference->inband.x264Version.c_str(), c.reference->inband.slicesPerFrame, c.reference->topLayout.c_str());
            if (++shown >= 25) break;
        }
        printf("Settings groups: %zu\n", seen.size());
        cleanupTempDirectory();
        return 0;
    }

    RepairOptions opt;
    opt.outputDir = outDir;
    opt.ffmpeg = findFfmpeg();
    printf("ffmpeg: %s\n", pathUtf8(opt.ffmpeg).c_str());
    std::atomic<bool> cancel{false};
    TaskControl ctl;
    ctl.cancel = &cancel;
    std::string last;
    DWORD started = GetTickCount();
    ctl.onProgress = [&](double p, const std::string& s) {
        if (s != last) {
            printf("  [%5.1f s] %3d%% %s\n", (GetTickCount() - started) / 1000.0, int(p * 100), s.c_str());
            fflush(stdout);
            last = s;
        }
    };
    MatchHints hints;
    RepairOutcome o;
    repairFile(broken, refs, opt, &hints, ctl, o);
    for (const auto& l : o.log) printf("  %s\n", l.c_str());
    printf("Result [%d]: %s\n", int(o.status), o.message.c_str());
    if (o.chosen >= 0) {
        const auto& c = o.candidates[size_t(o.chosen)];
        printf("Sample: score %d, final %d, %s\n", c.metaScore, c.finalScore, c.trialNote.c_str());
    }
    if (!o.output.empty()) printf("Output: %s\n", pathUtf8(o.output).c_str());
    if (o.chosen >= 0) {
        printf("Size: %s; duration %s; %.3f fps %s; frames %u; audio %u; B-frames %d; recognized %.1f%%; lost %s\n",
               humanSize(o.outputSize).c_str(), humanTime(o.timing.seconds).c_str(), o.timing.fps,
               o.timing.constantRate ? "constant" : "variable", o.timing.frames, o.timing.audioFrames, int(o.timing.hasReorder),
               o.coverage * 100, humanSize(o.lostBytes).c_str());
        printf("Audio gaps: %u, total %.2f s\n", o.timing.audioGaps, o.timing.audioGapSeconds);
    }
    printf("Time: %.1f s\n", (GetTickCount() - started) / 1000.0);
    cleanupTempDirectory();
    return (o.status == RepairStatus::Done || o.status == RepairStatus::DoneWithWarnings) ? 0 : 1;
}
