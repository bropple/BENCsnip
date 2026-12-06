/*
 * BENCsnip - the project file
 */

#include "sn_project.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace sn {

static const char *MAGIC = "bencsnip";
static const int FORMAT = 1;

static std::string dirname_of(const std::string &p)
{
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? std::string(".") : p.substr(0, s);
}

static std::string basename_of(const std::string &p)
{
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}

static bool is_absolute(const std::string &p)
{
    if (p.empty()) return false;
    if (p[0] == '/' || p[0] == '\\') return true;
    return p.size() > 2 && p[1] == ':';        /* C:\ */
}

static bool exists(const std::string &p)
{
    FILE *f = fopen(p.c_str(), "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

/* ------------------------------------------------------------------ *
 * Import
 * ------------------------------------------------------------------ */

int importFile(Project &p, const std::string &path, std::string *err)
{
    for (const BinItem &b : p.bin)
        if (b.info.path == path) return b.id;

    MediaInfo mi;
    if (!probe(path, &mi, err)) return 0;

    BinItem b;
    b.id = p.newId();
    b.info = mi;
    p.bin.push_back(b);

    /* The first video in decides what the project is, because the alternative
     * is asking, and nobody dropping a phone video into an editor wants a
     * dialog about resolution first. Changing it later is one field in the
     * export dialog. */
    static_cast<void>(0);
    bool firstVideo = mi.hasVideo;
    for (const BinItem &o : p.bin)
        if (o.id != b.id && o.info.hasVideo) firstVideo = false;
    if (firstVideo) {
        p.width = mi.dispW();
        p.height = mi.dispH();

        /* Its size, but not its frame rate if it is a photograph. A still has
         * no rate of its own; what libav reports for one is whatever the
         * image demuxer defaults to - 25 for a png - and a project set to 25
         * because somebody imported a title card first is a project that
         * quietly resamples every video that follows. */
        if (mi.fps > 0 && !mi.still) p.fps = mi.fps;
    }

    p.dirty = true;
    return b.id;
}

bool relink(Project &p, int itemId, const std::string &path, std::string *err)
{
    BinItem *b = p.item(itemId);
    if (!b) { if (err) *err = "no such bin item"; return false; }

    MediaInfo mi;
    if (!probe(path, &mi, err)) return false;

    b->info = mi;
    b->missing = false;
    p.dirty = true;
    return true;
}

/* ------------------------------------------------------------------ *
 * Save
 * ------------------------------------------------------------------ */

/* A caption on one line.
 *
 * The text of a clip is the only thing in this format that can hold a newline
 * or a run of spaces that has to survive, so it is the only thing escaped: a
 * backslash for a backslash, \n for a line break. Everything else in the file
 * is numbers and a name that runs to the end of its line.
 */
static std::string escape_text(const std::string &s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (char ch : s) {
        if (ch == '\\') out += "\\\\";
        else if (ch == '\n') out += "\\n";
        else if (ch == '\r') continue;
        else out += ch;
    }
    return out;
}

static std::string unescape_text(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '\\' || i + 1 >= s.size()) { out += s[i]; continue; }
        const char n = s[++i];
        if (n == 'n') out += '\n';
        else if (n == '\\') out += '\\';
        else { out += '\\'; out += n; }
    }
    return out;
}

bool saveProject(const Project &p, const std::string &path, std::string *err)
{
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) { if (err) *err = "cannot write " + path; return false; }

    const std::string dir = dirname_of(path);

    fprintf(f, "%s %d\n", MAGIC, FORMAT);
    fprintf(f, "# %s project file. Paths are relative to this file where they can be.\n",
            "BENCsnip");
    fprintf(f, "name %s\n", p.name.c_str());
    fprintf(f, "video %d %d %.6f\n", p.width, p.height, p.fps);
    fprintf(f, "next %d\n", p.nextId);

    for (const BinItem &b : p.bin) {
        /* A project and its footage usually travel together, so a path
         * inside the project's own folder is stored relative: the folder can
         * then be moved or copied to another machine and still open. */
        std::string rel = b.info.path;
        if (rel.compare(0, dir.size(), dir) == 0 && rel.size() > dir.size() &&
            (rel[dir.size()] == '/' || rel[dir.size()] == '\\'))
            rel = rel.substr(dir.size() + 1);

        fprintf(f, "item %d %.6f %d %d %s\n", b.id, b.info.duration,
                b.info.hasVideo ? 1 : 0, b.info.hasAudio ? 1 : 0, rel.c_str());
    }

    for (const Track &t : p.tracks) {
        fprintf(f, "track %d %d %d %d %d %s\n", t.id, (int)t.kind, t.muted ? 1 : 0,
                t.locked ? 1 : 0, t.height, t.name.c_str());

        /* Its own line rather than more fields on the track line, and only
         * when there is something to say. A reader that predates this skips
         * a line it does not recognise; one that had to parse four more
         * numbers before the track's name would read the name as a number. */
        if (t.transformed())
            fprintf(f, "xform %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %d %d %d\n",
                    t.scaleX, t.x, t.y, t.cropL, t.cropR, t.cropT, t.cropB, t.scaleY,
                    t.stretch ? 1 : 0, t.flipH ? 1 : 0, t.flipV ? 1 : 0);

        /* Its own line for the same reason, and only when it is not unity, so
         * that a project nobody has touched the levels of is byte for byte the
         * file it was before this existed. */
        if (t.gain != 1.0) fprintf(f, "level %.6f\n", t.gain);

        /* One line per point on the effects curve, after the track and before
         * its clips. */
        for (const FxPoint &x : t.fx)
            fprintf(f, "fxp %.6f %.6f %d\n", x.t, x.v, x.hold ? 1 : 0);
        for (const Clip &c : t.clips) {
            /* The two zeroes are where a clip's fadeIn and fadeOut used to
             * be. The fields stay so that the eleven numbers on this line
             * keep their positions - a reader that predates the effects lane
             * still finds `repeat` where it expects it - and they are written
             * as nothing because there is nothing there any more. Fades are
             * on the track now; see the `fx` lines below. */
            fprintf(f, "clip %d %d %d %.6f %.6f %.6f %.4f %.4f %.4f %d %.6f\n",
                    c.id, c.source, c.link, c.in, c.out, c.pos, c.gain,
                    0.0, 0.0, c.muted ? 1 : 0, c.repeat);

            /* Its own line, and only when it is one channel of several. A
             * clip playing the whole file says nothing, which is every clip
             * in every project written before this existed. */
            if (c.channel >= 0) fprintf(f, "chan %d\n", c.channel);

            /* Where its tail was cut, if it was: its own line for the same
             * reason, and an older reader that skips it gets a clip that
             * uncovers the rest of the file when stretched, as it always did. */
            if (c.cutOut >= 0) fprintf(f, "cut %.6f\n", c.cutOut);

            /* What a caption says and how it looks, on its own lines after
             * the clip they belong to - the arrangement `xform` and `level`
             * already use, and for the same reasons: an older reader skips a
             * line it does not know, and nothing had to be squeezed onto the
             * clip line in front of a field that is already there.
             *
             * Only on text tracks. Every clip carries a TextStyle because a
             * caption is a clip; writing an unused one under every piece of
             * footage would treble the size of a project file to say nothing. */
            if (t.kind != TRACK_TEXT) continue;

            fprintf(f, "tstyle %.6f %.6f %.6f %.6f %u %u %.6f %d %.6f\n",
                    c.text.size, c.text.x, c.text.y, c.text.rotation,
                    (unsigned)c.text.fill, (unsigned)c.text.outline,
                    c.text.outlineWidth, c.text.align, c.text.lineSpacing);
            if (!c.text.font.empty()) fprintf(f, "tfont %s\n", c.text.font.c_str());
            if (!c.text.text.empty())
                fprintf(f, "tstr %s\n", escape_text(c.text.text).c_str());
        }
    }

    fclose(f);
    return true;
}

/* ------------------------------------------------------------------ *
 * Load
 * ------------------------------------------------------------------ */

/* A number read out of a file, made safe.
 *
 * Not because this program writes bad ones - it cannot any more - but because
 * a project file is a text file, and text files get hand-edited, truncated,
 * merged and produced by other things. "nan" and "inf" are both spellings
 * scanf accepts, and a NaN is worse than a wrong number: it is never less
 * than anything and never greater than anything, so it walks through every
 * clamp in the program untouched and comes out the far end as a clip of no
 * length or a caption of no size. */
static double sane(double v, double lo, double hi, double fallback)
{
    if (!std::isfinite(v)) return fallback;
    return v < lo ? lo : (v > hi ? hi : v);
}

bool loadProject(Project *out, const std::string &path, std::string *err)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) { if (err) *err = "cannot open " + path; return false; }

    char line[4096];
    if (!fgets(line, sizeof line, f)) { fclose(f); if (err) *err = "empty file"; return false; }

    int ver = 0;
    char magic[32] = {0};
    if (sscanf(line, "%31s %d", magic, &ver) != 2 || strcmp(magic, MAGIC) != 0) {
        fclose(f);
        if (err) *err = basename_of(path) + " is not a BENCsnip project";
        return false;
    }
    if (ver > FORMAT) {
        fclose(f);
        if (err) *err = "project was written by a newer BENCsnip (format " +
                        std::to_string(ver) + ")";
        return false;
    }

    Project p;
    p.tracks.clear();
    p.path = path;
    p.name = basename_of(path);
    const std::string dir = dirname_of(path);

    int trackAt = -1;
    int droppedFades = 0;
    int clipAt = -1;   /* which clip the tstyle/tfont/tstr lines belong to */

    while (fgets(line, sizeof line, f)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = 0;
        if (line[0] == '#' || line[0] == 0) continue;

        if (!strncmp(line, "name ", 5)) {
            p.name = line + 5;
        } else if (!strncmp(line, "video ", 6)) {
            sscanf(line + 6, "%d %d %lf", &p.width, &p.height, &p.fps);
            p.fps = sane(p.fps, 1.0, 1000.0, 30.0);
            if (p.width < 1 || p.width > 16384) p.width = 1920;
            if (p.height < 1 || p.height > 16384) p.height = 1080;
        } else if (!strncmp(line, "next ", 5)) {
            p.nextId = atoi(line + 5);
        } else if (!strncmp(line, "item ", 5)) {
            int id = 0, hv = 0, ha = 0;
            double dur = 0;
            int used = 0;
            if (sscanf(line + 5, "%d %lf %d %d %n", &id, &dur, &hv, &ha, &used) < 4) continue;
            std::string rel = line + 5 + used;

            std::string full = is_absolute(rel) ? rel : dir + "/" + rel;
            if (!exists(full) && exists(rel)) full = rel;

            BinItem b;
            b.id = id;
            std::string perr;
            if (!probe(full, &b.info, &perr)) {
                /* Keep the edit. A missing file is a relink, not a lost
                 * afternoon. */
                b.missing = true;
                b.info.path = full;
                b.info.name = basename_of(full);
                b.info.duration = dur;
                b.info.hasVideo = hv != 0;
                b.info.hasAudio = ha != 0;
            }
            p.bin.push_back(b);
        } else if (!strncmp(line, "track ", 6)) {
            Track t;
            int kind = 0, muted = 0, locked = 0, used = 0;
            if (sscanf(line + 6, "%d %d %d %d %d %n", &t.id, &kind, &muted, &locked,
                       &t.height, &used) < 5) continue;
            t.kind = kind == TRACK_AUDIO ? TRACK_AUDIO
                     : kind == TRACK_TEXT ? TRACK_TEXT
                                          : TRACK_VIDEO;
            t.muted = muted != 0;
            t.locked = locked != 0;
            t.name = line + 6 + used;
            p.tracks.push_back(t);
            trackAt = (int)p.tracks.size() - 1;
            clipAt = -1;
        } else if (!strncmp(line, "xform ", 6)) {
            if (trackAt < 0) continue;
            Track &t = p.tracks[trackAt];
            int stretch = 0, fh = 0, fv = 0;
            /* The last four arrived later, in two goes. A file written before
             * any of them has one scale for both axes, no stretching and no
             * mirrors, which is what these defaults say. */
            const int got = sscanf(line + 6, "%lf %lf %lf %lf %lf %lf %lf %lf %d %d %d",
                                   &t.scaleX, &t.x, &t.y, &t.cropL, &t.cropR, &t.cropT,
                                   &t.cropB, &t.scaleY, &stretch, &fh, &fv);
            if (got < 8) t.scaleY = t.scaleX;
            t.stretch = stretch != 0;
            t.flipH = fh != 0;
            t.flipV = fv != 0;

            t.scaleX = sane(t.scaleX, 0.01, 8.0, 1.0);
            t.scaleY = sane(t.scaleY, 0.01, 8.0, 1.0);
            t.x = sane(t.x, -8.0, 8.0, 0.0);
            t.y = sane(t.y, -8.0, 8.0, 0.0);
            t.cropL = sane(t.cropL, 0.0, 0.95, 0.0);
            t.cropR = sane(t.cropR, 0.0, 0.95, 0.0);
            t.cropT = sane(t.cropT, 0.0, 0.95, 0.0);
            t.cropB = sane(t.cropB, 0.0, 0.95, 0.0);
        } else if (!strncmp(line, "fxp ", 4)) {
            if (trackAt < 0) continue;
            FxPoint x;
            int hold = 0;
            if (sscanf(line + 4, "%lf %lf %d", &x.t, &x.v, &hold) < 2) continue;
            x.hold = hold != 0;
            x.t = sane(x.t, 0.0, 1e6, 0.0);
            x.v = sane(x.v, 0.0, 1.0, 1.0);
            p.tracks[trackAt].fx.push_back(x);
        } else if (!strncmp(line, "fx ", 3)) {
            /* A ramp, from the short-lived arrangement where the lane held
             * ramps rather than points. Two points say the same thing, so it
             * is read rather than dropped - a project written last week
             * should not lose its fades to a change of mind about how they
             * are stored. */
            if (trackAt < 0) continue;
            int kind = 0;
            double from = 0, to = 0, va = 0, vb = 1;
            if (sscanf(line + 3, "%d %lf %lf %lf %lf", &kind, &from, &to, &va, &vb) < 5)
                continue;
            from = sane(from, 0.0, 1e6, 0.0);
            to = sane(to, 0.0, 1e6, 0.0);
            if (to <= from) continue;
            p.tracks[trackAt].fx.push_back(FxPoint{from, sane(va, 0.0, 1.0, 0.0), false});
            p.tracks[trackAt].fx.push_back(FxPoint{to, sane(vb, 0.0, 1.0, 1.0), false});
        } else if (!strncmp(line, "level ", 6)) {
            if (trackAt < 0) continue;
            double g = 1.0;
            /* Clamped to the range the fader offers. A hand-edited file
             * asking for forty is a mix nobody can find the way back from,
             * and the renderer would clip it to a square wave anyway. */
            if (sscanf(line + 6, "%lf", &g) == 1)
                p.tracks[trackAt].gain = sane(g, 0.0, 2.0, 1.0);
        } else if (!strncmp(line, "clip ", 5)) {
            if (trackAt < 0) continue;
            Clip c;
            int muted = 0;
            /* The repeat count is the eleventh field and arrived later, so a
             * file without one is a file from before looping existed and
             * means once. */
            double fadeIn = 0, fadeOut = 0;
            if (sscanf(line + 5, "%d %d %d %lf %lf %lf %lf %lf %lf %d %lf",
                       &c.id, &c.source, &c.link, &c.in, &c.out, &c.pos,
                       &c.gain, &fadeIn, &fadeOut, &muted, &c.repeat) < 10)
                continue;

            /* Fades used to live here, two numbers on every clip. They are
             * read and dropped rather than turned into ramps on the track's
             * effects lane, which is what the person who asked for the lane
             * asked for. Counted, so that a project which comes back looking
             * different can be told why instead of leaving somebody to
             * wonder. */
            if (fadeIn > 0.0 || fadeOut > 0.0) droppedFades++;
            c.in = sane(c.in, 0.0, 1e6, 0.0);
            c.out = sane(c.out, 0.0, 1e6, 0.0);
            c.pos = sane(c.pos, 0.0, 1e6, 0.0);
            c.gain = sane(c.gain, 0.0, 2.0, 1.0);
            c.repeat = sane(c.repeat, 0.0, 1e6, 1.0);
            if (!(c.repeat > 0)) c.repeat = 1.0;
            c.muted = muted != 0;
            if (c.dur() > 0) {
                p.tracks[trackAt].clips.push_back(c);
                clipAt = (int)p.tracks[trackAt].clips.size() - 1;
            }
        } else if (!strncmp(line, "chan ", 5)) {
            if (trackAt < 0 || clipAt < 0) continue;
            int ch = -1;
            if (sscanf(line + 5, "%d", &ch) == 1 && ch >= 0)
                p.tracks[trackAt].clips[clipAt].channel = ch;
        } else if (!strncmp(line, "cut ", 4)) {
            if (trackAt < 0 || clipAt < 0) continue;
            double at = -1.0;
            if (sscanf(line + 4, "%lf", &at) == 1 && std::isfinite(at) && at >= 0)
                p.tracks[trackAt].clips[clipAt].cutOut = at;
        } else if (!strncmp(line, "tstyle ", 7)) {
            if (trackAt < 0 || clipAt < 0) continue;
            TextStyle &st = p.tracks[trackAt].clips[clipAt].text;
            unsigned fill = 0xffffffffu, outline = 0x000000ffu;
            sscanf(line + 7, "%lf %lf %lf %lf %u %u %lf %d %lf", &st.size, &st.x,
                   &st.y, &st.rotation, &fill, &outline, &st.outlineWidth,
                   &st.align, &st.lineSpacing);
            st.fill = (Rgba)fill;
            st.outline = (Rgba)outline;

            st.size = sane(st.size, 0.001, 4.0, 0.09);
            st.x = sane(st.x, -8.0, 8.0, 0.0);
            st.y = sane(st.y, -8.0, 8.0, 0.0);
            st.rotation = sane(st.rotation, -360.0, 360.0, 0.0);
            st.outlineWidth = sane(st.outlineWidth, 0.0, 2.0, 0.0);
            st.lineSpacing = sane(st.lineSpacing, 0.05, 10.0, 1.2);
            if (st.align < 0 || st.align > 2) st.align = 1;
        } else if (!strncmp(line, "tfont ", 6)) {
            if (trackAt < 0 || clipAt < 0) continue;
            p.tracks[trackAt].clips[clipAt].text.font = line + 6;
        } else if (!strncmp(line, "tstr ", 5)) {
            if (trackAt < 0 || clipAt < 0) continue;
            p.tracks[trackAt].clips[clipAt].text.text = unescape_text(line + 5);
        }
    }
    fclose(f);

    if (p.tracks.empty()) {
        Project fresh = newProject();
        p.tracks = fresh.tracks;
    }

    /* Ids in the file are trusted, but a file edited by hand might repeat
     * one, and everything downstream looks clips up by id. */
    int maxId = p.nextId - 1;
    for (const BinItem &b : p.bin) maxId = std::max(maxId, b.id);
    for (const Track &t : p.tracks) {
        maxId = std::max(maxId, t.id);
        for (const Clip &c : t.clips) maxId = std::max(maxId, std::max(c.id, c.link));
    }
    p.nextId = maxId + 1;

    for (Track &t : p.tracks) {
        std::sort(t.clips.begin(), t.clips.end(),
                  [](const Clip &a, const Clip &b) { return a.pos < b.pos; });
        std::sort(t.fx.begin(), t.fx.end(),
                  [](const FxPoint &a, const FxPoint &b) { return a.t < b.t; });
    }

    if (droppedFades && err)
        *err = std::to_string(droppedFades) +
               (droppedFades == 1 ? " fade was" : " fades were") +
               " dropped: fades are on the effects lane now";

    p.dirty = false;
    *out = p;
    return true;
}

} /* namespace sn */
