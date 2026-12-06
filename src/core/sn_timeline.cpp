/*
 * BENCsnip - the edit
 */

#include "sn_timeline.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace sn {

/* Times are seconds in a double. At an hour, a double still resolves about a
 * nanosecond, so the only thing that needs care is comparing two times that
 * ought to be equal after arithmetic - hence one epsilon, used everywhere. */
static const double EPS = 1e-6;

static bool before(double a, double b) { return a < b - EPS; }

/* ------------------------------------------------------------------ *
 * Track / Project lookups
 * ------------------------------------------------------------------ */

const Clip *Track::at(double t) const
{
    for (const Clip &c : clips)
        if (c.covers(t)) return &c;
    return nullptr;
}

Clip *Track::at(double t)
{
    return const_cast<Clip *>(static_cast<const Track *>(this)->at(t));
}

double Track::fxAt(double t) const
{
    if (fx.empty()) return 1.0;
    if (t <= fx.front().t) return fx.front().v;
    if (t >= fx.back().t) return fx.back().v;

    /* The segment t falls in. A handful of points on a lane, walked; a binary
     * search would be the same answer and more to read. */
    for (size_t i = 1; i < fx.size(); i++) {
        if (fx[i].t < t) continue;

        const FxPoint &p0 = fx[i - 1], &p1 = fx[i];
        if (p0.hold) return p0.v;

        const double span = p1.t - p0.t;
        if (span <= 0.0) return p1.v;
        return p0.v + (p1.v - p0.v) * ((t - p0.t) / span);
    }
    return fx.back().v;
}

bool Track::transformed() const
{
    return std::fabs(scaleX - 1.0) > 1e-6 || std::fabs(scaleY - 1.0) > 1e-6 ||
           stretch || flipH || flipV || std::fabs(x) > 1e-6 || std::fabs(y) > 1e-6 ||
           cropL > 1e-6 || cropR > 1e-6 || cropT > 1e-6 || cropB > 1e-6;
}

void Track::resetTransform()
{
    scaleX = scaleY = 1.0;
    stretch = false;
    flipH = flipV = false;
    x = y = 0.0;
    cropL = cropR = cropT = cropB = 0.0;
}

LayerRect trackLayerRect(const Track &t, double srcW, double srcH, double canvasW,
                         double canvasH)
{
    /* The crop first, because it changes the shape that gets fitted. */
    const double keepX = std::max(0.02, 1.0 - t.cropL - t.cropR);
    const double keepY = std::max(0.02, 1.0 - t.cropT - t.cropB);

    const double sw = std::max(1.0, srcW * keepX);
    const double sh = std::max(1.0, srcH * keepY);

    /* The box the picture goes in, and then the picture in it: fitted and
     * letterboxed, or stretched to fill, depending on the aspect lock. */
    const double boxW = std::max(1.0, canvasW * std::max(0.01, t.scaleX));
    const double boxH = std::max(1.0, canvasH * std::max(0.01, t.scaleY));

    LayerRect r;
    if (t.stretch) {
        r.w = boxW;
        r.h = boxH;
    } else {
        const double sa = sw / sh, ba = boxW / boxH;
        r.w = sa > ba ? boxW : boxH * sa;
        r.h = sa > ba ? boxW / sa : boxH;
    }

    /* Where it sits is the space left over, split by x and y: -1 is hard
     * against the left or top, +1 against the right or bottom. */
    r.x = (canvasW - r.w) * 0.5 * (1.0 + t.x);
    r.y = (canvasH - r.h) * 0.5 * (1.0 + t.y);
    return r;
}

void trackSetLayerRect(Track *t, const LayerRect &r, double canvasW, double canvasH)
{
    if (!t || canvasW < 1.0 || canvasH < 1.0) return;

    t->scaleX = std::max(0.01, r.w / canvasW);
    t->scaleY = std::max(0.01, r.h / canvasH);

    /* A picture as big as the canvas has no space left over to be a fraction
     * of, so there is no position that means anything and it is centred. */
    const double freeW = canvasW - r.w, freeH = canvasH - r.h;
    t->x = std::fabs(freeW) < 1.0 ? 0.0 : 2.0 * r.x / freeW - 1.0;
    t->y = std::fabs(freeH) < 1.0 ? 0.0 : 2.0 * r.y / freeH - 1.0;

    t->x = std::max(-4.0, std::min(4.0, t->x));
    t->y = std::max(-4.0, std::min(4.0, t->y));
}

const BinItem *Project::item(int id) const
{
    for (const BinItem &b : bin)
        if (b.id == id) return &b;
    return nullptr;
}

BinItem *Project::item(int id)
{
    return const_cast<BinItem *>(static_cast<const Project *>(this)->item(id));
}

const Track *Project::track(int idx) const
{
    if (idx < 0 || idx >= (int)tracks.size()) return nullptr;
    return &tracks[idx];
}

Track *Project::track(int idx)
{
    return const_cast<Track *>(static_cast<const Project *>(this)->track(idx));
}

const Clip *Project::clip(const ClipRef &r) const
{
    const Track *t = track(r.track);
    if (!t) return nullptr;
    for (const Clip &c : t->clips)
        if (c.id == r.clip) return &c;
    return nullptr;
}

Clip *Project::clip(const ClipRef &r)
{
    return const_cast<Clip *>(static_cast<const Project *>(this)->clip(r));
}

double Project::duration() const
{
    double d = 0;
    for (const Track &t : tracks)
        if (!t.clips.empty()) d = std::max(d, t.clips.back().end());
    return d;
}

int Project::firstTrack(TrackKind k) const
{
    for (size_t i = 0; i < tracks.size(); i++)
        if (tracks[i].kind == k) return (int)i;
    return -1;
}

static void sort_track(Track &t)
{
    std::sort(t.clips.begin(), t.clips.end(),
              [](const Clip &a, const Clip &b) { return a.pos < b.pos; });
}

static bool track_free(const Track &t, double a, double b, int ignoreId = 0)
{
    for (const Clip &c : t.clips) {
        if (c.id == ignoreId) continue;
        if (before(c.pos, b) && before(a, c.end())) return false;
    }
    return true;
}

/* "V", "A", "T" - what a track of this kind is called before its number. */
static std::string kind_prefix(TrackKind k)
{
    return k == TRACK_VIDEO ? "V" : k == TRACK_AUDIO ? "A" : "T";
}

/* Where a new track of this kind goes when nobody said.
 *
 * Below the ones already there, in every case, which is what somebody adding
 * a track means by adding one: a new row appears under the last row of its
 * sort rather than above the first, and nothing that was already on screen
 * changes place. A new video track used to go to the top - the back of the
 * picture - on the theory that a new track is a background; in practice it
 * put the thing you just added behind everything and looked like it had not
 * been added at all.
 *
 * The three kinds differ only in what "the ones already there" means:
 *
 *   video   after the last video track, which leaves it behind any captions.
 *           A new video track in front of the captions would hide them.
 *   text    after the last track in the visual band, so a caption is in front
 *           of the pictures rather than behind one.
 *   audio   the end of the list, which is where the audio band already ends.
 */
static int default_insert(const Project &p, TrackKind kind)
{
    if (kind == TRACK_AUDIO) return (int)p.tracks.size();

    int at = 0;
    for (size_t i = 0; i < p.tracks.size(); i++) {
        const bool counts = kind == TRACK_VIDEO ? p.tracks[i].kind == TRACK_VIDEO
                                                : visualTrack(p.tracks[i].kind);
        if (counts) at = (int)i + 1;
    }
    return at;
}

int Project::freeTrack(TrackKind k, double a, double b)
{
    for (size_t i = 0; i < tracks.size(); i++)
        if (tracks[i].kind == k && !tracks[i].locked && track_free(tracks[i], a, b))
            return (int)i;

    /* None free: add one, in the same place the +V, +A and caption buttons
     * would have put it. Two rules for where a track goes is one rule too
     * many - a track made because a drop needed one and a track made because
     * somebody asked for one should land in the same row. */
    Track t;
    t.id = newId();
    t.kind = k;

    int n = 0;
    for (const Track &x : tracks) if (x.kind == k) n++;
    t.name = kind_prefix(k) + std::to_string(n + 1);

    const int insert = default_insert(*this, k);
    tracks.insert(tracks.begin() + insert, t);
    return insert;
}

/* ------------------------------------------------------------------ *
 * Tracks
 * ------------------------------------------------------------------ */

/* Video above audio, always. Given a wanted position, this is the nearest one
 * that does not put a video track under an audio one. */
/* The run of the list this kind is allowed to sit in. Its band rather than
 * its exact kind: a text track belongs among the video tracks, in front of
 * some and behind others, which is the whole point of it being a track. */
static int clamp_into_kind(const Project &p, TrackKind kind, int want)
{
    int first = 0, last = 0;
    for (size_t i = 0; i < p.tracks.size(); i++) {
        if (sameBand(p.tracks[i].kind, kind)) { first = (int)i; break; }
        first = (int)i + 1;
    }
    last = first;
    for (size_t i = (size_t)first; i < p.tracks.size(); i++) {
        if (!sameBand(p.tracks[i].kind, kind)) break;
        last = (int)i + 1;
    }

    if (want < first) return first;
    if (want > last) return last;
    return want;
}

int addTrack(Project &p, TrackKind kind, int atIndex)
{
    Track t;
    t.id = p.newId();
    t.kind = kind;

    /* Numbered by how many of its kind there are, not by position, so adding
     * one in the middle does not renumber the others under someone's cursor. */
    int n = 0;
    for (const Track &x : p.tracks)
        if (x.kind == kind) n++;
    t.name = kind_prefix(kind) + std::to_string(n + 1);

    int at = atIndex;
    if (at < 0) at = default_insert(p, kind);
    at = clamp_into_kind(p, kind, at);

    p.tracks.insert(p.tracks.begin() + at, t);
    p.dirty = true;
    return at;
}

bool removeTrack(Project &p, int idx)
{
    const Track *t = p.track(idx);
    if (!t) return false;

    /* Something has to be left to drop a file onto - but only for the kinds
     * a file can be dropped onto. A project with no text track at all is an
     * ordinary project, and the last one has to be removable or adding a
     * caption is a decision nobody can take back. */
    if (t->kind != TRACK_TEXT) {
        int n = 0;
        for (const Track &x : p.tracks)
            if (x.kind == t->kind) n++;
        if (n < 2) return false;
    }

    p.tracks.erase(p.tracks.begin() + idx);
    p.dirty = true;
    return true;
}

int moveTrack(Project &p, int idx, int delta)
{
    if (idx < 0 || idx >= (int)p.tracks.size() || delta == 0) return idx;

    const int to = idx + (delta > 0 ? 1 : -1);
    if (to < 0 || to >= (int)p.tracks.size()) return idx;
    /* Only within its own band: swapping a video track with an audio one would
     * shuffle the two halves of the list together. A text track and a video
     * track are the same band and do swap, because which of them is in front
     * is exactly what somebody reordering them is deciding. */
    if (!sameBand(p.tracks[to].kind, p.tracks[idx].kind)) return idx;

    std::swap(p.tracks[idx], p.tracks[to]);
    p.dirty = true;
    return to;
}

Project newProject()
{
    Project p;
    Track v;
    v.id = p.newId();
    v.kind = TRACK_VIDEO;
    v.name = "V1";
    Track a;
    a.id = p.newId();
    a.kind = TRACK_AUDIO;
    a.name = "A1";
    p.tracks.push_back(v);
    p.tracks.push_back(a);
    return p;
}

/* ------------------------------------------------------------------ *
 * Editing
 * ------------------------------------------------------------------ */

/* Make room over [a,b) on a track: anything overlapping is trimmed, split or
 * removed. A drop lands on top of what is there, which is what every editor
 * does and what dragging one clip onto another visibly means. */
/* --- cutting one clip in two ------------------------------------------ *
 *
 * Both halves of a cut at timeline time t, for any t strictly inside the clip.
 * Splitting and dropping one clip over another both come here, so the two
 * cannot disagree about what a cut is.
 *
 * A plain clip is easy: the head stops at the cut, the tail starts there. A
 * looped one is not, because `in` and `out` are one pass and `repeat` is how
 * many. Cutting one used to move `out` and leave `repeat` alone - which
 * changed the length of every pass, so a four second loop cut at six seconds
 * became two seconds three times over. Now the head keeps its pass and loses
 * some repeats, and the tail is what was actually there.
 */

/* The part before t. Its tail is a cut, and remembers it. */
static Clip cut_head(const Clip &c, double t)
{
    Clip h = c;
    const double local = t - c.pos;
    const double cyc = c.cycle();

    if (c.looped() && cyc > EPS && local > cyc + EPS) {
        /* Whole passes and part of another: the same pass, fewer times. */
        h.repeat = local / cyc;
        h.cutOut = c.out;
    } else {
        h.out = c.in + local;
        h.repeat = 1.0;
        h.cutOut = h.out;
    }
    return h;
}

/* The part from t on: one clip, or two when t falls part way through a pass
 * of a loop - the rest of that pass, then the passes after it. A clip plays
 * a pass from its start, so a loop that starts in the middle of one cannot be
 * a single clip. Returns how many it wrote. Ids are left to the caller. */
static int cut_tail(const Clip &c, double t, Clip out[2])
{
    const double local = t - c.pos;
    const double cyc = c.cycle();
    const double left = c.end() - t;

    Clip a = c;
    a.pos = t;

    if (!c.looped() || cyc <= EPS) {
        a.in = c.in + local;
        out[0] = a;
        return 1;
    }

    double phase = local - cyc * std::floor(local / cyc);
    if (phase < EPS || cyc - phase < EPS) phase = 0.0;

    if (phase == 0.0) {
        /* On a boundary: the same pass, the remaining times. */
        if (left <= cyc + EPS) {
            a.out = a.in + std::min(left, cyc);
            a.repeat = 1.0;
        } else {
            a.repeat = left / cyc;
        }
        out[0] = a;
        return 1;
    }

    const double first = cyc - phase;   /* what is left of this pass */
    a.in = c.in + phase;
    a.repeat = 1.0;
    if (left <= first + EPS) {
        a.out = a.in + left;
        out[0] = a;
        return 1;
    }
    a.out = c.out;
    out[0] = a;

    Clip b = c;
    b.pos = t + first;
    const double rest = left - first;
    if (rest <= cyc + EPS) {
        b.out = b.in + std::min(rest, cyc);
        b.repeat = 1.0;
    } else {
        b.repeat = rest / cyc;
    }
    out[1] = b;
    return 2;
}

/* Remove everything in [a, b) on a track, cutting clips that straddle an edge.
 * New pieces get id 0, which addClip renumbers. */
static void clear_range(Track &t, double a, double b, int ignoreId)
{
    std::vector<Clip> out;
    out.reserve(t.clips.size() + 2);

    for (const Clip &c : t.clips) {
        if (c.id == ignoreId || !before(c.pos, b) || !before(a, c.end())) {
            out.push_back(c);
            continue;
        }

        const bool headKept = before(c.pos, a);
        const bool tailKept = before(b, c.end());

        if (headKept) out.push_back(cut_head(c, a));
        if (tailKept) {
            Clip parts[2];
            const int n = cut_tail(c, b, parts);
            for (int i = 0; i < n; i++) {
                if (headKept || i > 0) parts[i].id = 0;
                out.push_back(parts[i]);
            }
        }
        /* Neither kept: the clip was entirely covered, so it is gone. */
    }

    t.clips.swap(out);
}

Clip *addClip(Project &p, int trackIdx, const Clip &in)
{
    Track *t = p.track(trackIdx);
    if (!t) return nullptr;

    Clip c = in;
    if (c.id == 0) c.id = p.newId();
    if (c.pos < 0) c.pos = 0;
    if (c.dur() <= EPS) return nullptr;

    clear_range(*t, c.pos, c.end(), c.id);
    for (Clip &x : t->clips)
        if (x.id == 0) x.id = p.newId();   /* the tail of something split */

    t->clips.push_back(c);
    sort_track(*t);
    p.dirty = true;

    for (Clip &x : t->clips)
        if (x.id == c.id) return &x;
    return nullptr;
}

double placeItem(Project &p, int itemId, double t, int videoTrack, int audioTrack)
{
    const BinItem *b = p.item(itemId);
    if (!b) return t;

    double dur = b->info.duration;
    if (dur <= 0) dur = 5.0;    /* a stream with no duration: give it five
                                   seconds, which the user can trim out */
    if (t < 0) t = 0;

    const int link = p.newId();
    const bool both = b->info.hasVideo && b->info.hasAudio &&
                      videoTrack != NO_TRACK && audioTrack != NO_TRACK;

    /* A negative track number below -1 means "not this kind at all", which is
     * what dropping a file onto an audio track asks for: the sound, and not a
     * video track invented above it. */
    if (b->info.hasVideo && videoTrack != NO_TRACK) {
        int tr = videoTrack >= 0 ? videoTrack : p.freeTrack(TRACK_VIDEO, t, t + dur);
        Clip c;
        c.source = itemId;
        c.in = 0;
        c.out = dur;
        c.pos = t;
        c.link = both ? link : 0;
        addClip(p, tr, c);
    }
    if (b->info.hasAudio && audioTrack != NO_TRACK) {
        int tr = audioTrack >= 0 ? audioTrack : p.freeTrack(TRACK_AUDIO, t, t + dur);
        Clip c;
        c.source = itemId;
        c.in = 0;
        c.out = dur;
        c.pos = t;
        c.link = both ? link : 0;
        addClip(p, tr, c);
    }

    p.dirty = true;
    return t + dur;
}

/* Every clip that moves with this one, as (track index, clip id). */
static std::vector<ClipRef> linked(const Project &p, const ClipRef &r)
{
    std::vector<ClipRef> v;
    const Clip *c = p.clip(r);
    if (!c) return v;
    v.push_back(r);
    if (!c->link) return v;

    for (size_t ti = 0; ti < p.tracks.size(); ti++)
        for (const Clip &x : p.tracks[ti].clips)
            if (x.link == c->link && !(x.id == c->id && (int)ti == r.track))
                v.push_back(ClipRef{(int)ti, x.id});
    return v;
}

void fxTidy(Track &t)
{
    std::sort(t.fx.begin(), t.fx.end(),
              [](const FxPoint &a, const FxPoint &b) { return a.t < b.t; });

    for (FxPoint &p : t.fx) {
        if (p.t < 0.0) p.t = 0.0;
        if (p.v < 0.0) p.v = 0.0;
        if (p.v > 1.0) p.v = 1.0;
    }

    /* Two points at the same moment are one point with an argument. The later
     * one wins, because it is the one just dragged there. */
    for (size_t i = 1; i < t.fx.size();) {
        if (t.fx[i].t - t.fx[i - 1].t < 1e-6) t.fx.erase(t.fx.begin() + (long)(i - 1));
        else i++;
    }
}

void fxPreset(Track &t, FxShape shape, double from, double to, int cycles)
{
    if (to <= from) return;
    if (cycles < 1) cycles = 1;

    /* Out with whatever was in that stretch. A preset is a statement about a
     * range, and leaving the old points inside it would make the result a
     * combination of two things nobody asked for. */
    std::vector<FxPoint> keep;
    for (const FxPoint &p : t.fx)
        if (p.t < from - 1e-9 || p.t > to + 1e-9) keep.push_back(p);

    const double len = to - from;
    std::vector<FxPoint> made;

    switch (shape) {
    case FX_FADE_IN:
        made.push_back(FxPoint{from, 0.0, false});
        made.push_back(FxPoint{to, 1.0, false});
        break;

    case FX_FADE_OUT:
        made.push_back(FxPoint{from, 1.0, false});
        made.push_back(FxPoint{to, 0.0, false});
        break;

    case FX_IN_OUT: {
        /* A quarter up, a half held, a quarter down. The hold is what makes
         * it useful: a triangle would be at full for one instant. */
        const double q = len * 0.25;
        made.push_back(FxPoint{from, 0.0, false});
        made.push_back(FxPoint{from + q, 1.0, false});
        made.push_back(FxPoint{to - q, 1.0, false});
        made.push_back(FxPoint{to, 0.0, false});
        break;
    }

    case FX_PULSE: {
        /* Held points, so the edges are vertical. A square wave drawn with
         * sloped points is a triangle wave, and at four cycles across two
         * seconds the difference is the whole effect. */
        const double step = len / (cycles * 2);
        for (int i = 0; i < cycles * 2; i++)
            made.push_back(FxPoint{from + step * i, (i % 2) ? 0.0 : 1.0, true});
        made.push_back(FxPoint{to, 1.0, false});
        break;
    }

    case FX_WAVE: {
        /* Sixteen points a cycle. Straight lines between them, and at that
         * spacing the corners are under a pixel on any timeline anybody
         * zooms to - a real curve would need a shape per segment, which is a
         * bigger idea than this needs to be. */
        const int per = 16;
        const int n = cycles * per;
        for (int i = 0; i <= n; i++) {
            const double x = (double)i / per;   /* in cycles */
            const double v = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * x);
            made.push_back(FxPoint{from + len * ((double)i / n), v, false});
        }
        break;
    }
    }

    keep.insert(keep.end(), made.begin(), made.end());
    t.fx.swap(keep);
    fxTidy(t);
}

int splitChannels(Project &p, const ClipRef &r)
{
    Track *t = p.track(r.track);
    const Clip *src = p.clip(r);
    if (!t || !src || t->kind != TRACK_AUDIO) return 0;
    if (src->channel >= 0) return 0;            /* already one channel */

    const BinItem *b = p.item(src->source);
    if (!b || !b->info.hasAudio) return 0;

    const int n = b->info.chans;
    if (n < 2) return 0;                        /* mono is already split */

    /* Copied before anything moves: it points into a vector that is about to
     * be written to, and every track lookup below can reallocate it. */
    const Clip base = *src;

    if (!removeClip(p, r, false)) return 0;

    int made = 0;
    for (int ch = 0; ch < n; ch++) {
        Clip c = base;
        c.id = p.newId();
        c.channel = ch;
        c.link = 0;                             /* see the note in the header */

        const int into = p.freeTrack(TRACK_AUDIO, c.pos, c.end());
        if (into < 0) continue;
        if (addClip(p, into, c)) made++;
    }

    p.dirty = true;
    return made;
}

bool removeClip(Project &p, const ClipRef &r, bool rippleAfter)
{
    const Clip *c = p.clip(r);
    if (!c) return false;

    const double a = c->pos, b = c->end();
    std::vector<ClipRef> group = linked(p, r);

    for (const ClipRef &g : group) {
        Track *t = p.track(g.track);
        if (!t) continue;
        for (size_t i = 0; i < t->clips.size(); i++)
            if (t->clips[i].id == g.clip) { t->clips.erase(t->clips.begin() + i); break; }
    }

    if (rippleAfter) ripple(p, b, -(b - a));
    p.dirty = true;
    return true;
}

double moveClip(Project &p, ClipRef &r, int newTrack, double newPos)
{
    Clip *c = p.clip(r);
    if (!c) return 0;

    const Track *dst = p.track(newTrack);
    if (!dst || dst->locked) newTrack = r.track;
    dst = p.track(newTrack);
    if (!dst) return c->pos;

    /* A clip only goes on a track of its own kind: video on video, audio on
     * audio. Dragging a video clip down into the audient half is a slip of
     * the mouse, not a request. */
    const Track *src = p.track(r.track);
    if (!src || dst->kind != src->kind) newTrack = r.track;

    if (newPos < 0) newPos = 0;

    const double delta = newPos - c->pos;
    const int dtrack = newTrack - r.track;

    /* Linked clips move together, and either all of them move or none do.
     * Each lifted clip is kept beside the reference it came from rather than
     * in a parallel vector: one clip that could not be found would otherwise
     * shift every later index by one and move the wrong clips. */
    struct Lifted {
        ClipRef from;
        Clip clip;
    };
    std::vector<Lifted> lifted;

    for (const ClipRef &g : linked(p, r)) {
        Track *t = p.track(g.track);
        if (!t) continue;
        for (size_t i = 0; i < t->clips.size(); i++)
            if (t->clips[i].id == g.clip) {
                lifted.push_back(Lifted{g, t->clips[i]});
                t->clips.erase(t->clips.begin() + i);
                break;
            }
    }

    /* Place them back at the new position, each on the corresponding track. */
    ClipRef moved = r;
    for (Lifted &l : lifted) {
        int tt = l.from.track + (l.from.track == r.track ? dtrack : 0);
        Track *t = p.track(tt);
        if (!t || t->kind != p.tracks[l.from.track].kind) {
            tt = l.from.track;
            t = p.track(tt);
        }
        if (!t) continue;

        l.clip.pos += delta;
        if (l.clip.pos < 0) l.clip.pos = 0;
        Clip *placed = addClip(p, tt, l.clip);
        if (l.from == r && placed) moved = ClipRef{tt, placed->id};
    }

    r = moved;
    p.dirty = true;
    const Clip *now = p.clip(r);
    return now ? now->pos : newPos;
}

void trimClip(Project &p, const ClipRef &r, bool head, double newEdge)
{
    Clip *c = p.clip(r);
    if (!c) return;

    const BinItem *b = p.item(c->source);
    const double srcDur = b && b->info.duration > 0 ? b->info.duration : 1e9;
    const double minDur = 0.02;

    std::vector<ClipRef> group = linked(p, r);

    for (const ClipRef &g : group) {
        Clip *x = p.clip(g);
        Track *t = p.track(g.track);
        if (!x || !t) continue;

        if (head) {
            double lim = 0;                   /* the clip before it        */
            for (const Clip &o : t->clips)
                if (o.id != x->id && o.end() <= x->pos + EPS) lim = std::max(lim, o.end());

            double e = newEdge;
            e = std::max(e, lim);
            e = std::max(e, x->pos - x->in);  /* cannot start before frame 0 */
            e = std::min(e, x->end() - minDur);
            e = std::min(e, x->pos + x->cycle() - minDur);  /* nor after its own end */

            const double d = e - x->pos;
            x->in += d;
            x->pos = e;
        } else {
            double lim = 1e18;                /* the clip after it         */
            for (const Clip &o : t->clips)
                if (o.id != x->id && o.pos >= x->end() - EPS) lim = std::min(lim, o.pos);

            double e = newEdge;
            e = std::min(e, lim);
            e = std::max(e, x->pos + minDur);

            /* Up to the end of the source, the tail moves `out` - the clip is
             * simply longer. Past it, `out` has nowhere to go and the clip
             * repeats instead: four seconds of footage dragged out to a
             * minute is the same four seconds fifteen times, which is the
             * only sane reading of the gesture and saves doing it by hand.
             *
             * A tail that was cut stops at the cut instead of the end of the
             * file (see Clip::cutOut): what was snipped is what repeats.
             * Captions have no file and no cut, and simply get longer.
             *
             * `in` and `out` never leave the file either way. */
            const double edge = t->kind == TRACK_TEXT ? srcDur : x->loopEdge(srcDur);
            const double natural = x->pos + (edge - x->in);

            if (e <= natural + EPS) {
                x->out = x->in + (e - x->pos);
                x->repeat = 1.0;
            } else {
                x->out = edge;
                const double c = x->cycle();
                x->repeat = c > EPS ? (e - x->pos) / c : 1.0;
            }
        }

        sort_track(*t);
    }
    p.dirty = true;
}

int splitAt(Project &p, double t, const ClipRef *only)
{
    int n = 0;

    /* A split breaks the link between the two halves: they are separate
     * clips now, and dragging one should not drag the other. The pieces on
     * the far side of the cut stay linked to each other, though - the video
     * and the audio of the tail are still one thing - so each old link maps
     * to one new link, across every track. A looped clip cut part way
     * through a pass makes a second tail piece (see cut_tail), and those get
     * a link of their own the same way. */
    std::map<int, int> tailLink, restLink;
    auto relink = [&](std::map<int, int> &m, int old) {
        if (!old) return 0;
        auto it = m.find(old);
        if (it != m.end()) return it->second;
        return m[old] = p.newId();
    };

    for (size_t ti = 0; ti < p.tracks.size(); ti++) {
        Track &tr = p.tracks[ti];
        if (tr.locked) continue;
        if (only && only->track != (int)ti) continue;

        std::vector<Clip> add;
        for (Clip &c : tr.clips) {
            if (only && c.id != only->clip) continue;
            if (!before(c.pos, t) || !before(t, c.end())) continue;

            Clip parts[2];
            const int k = cut_tail(c, t, parts);
            for (int i = 0; i < k; i++) {
                parts[i].id = p.newId();
                parts[i].link = relink(i == 0 ? tailLink : restLink, c.link);
                add.push_back(parts[i]);
            }
            c = cut_head(c, t);
            n++;
        }

        for (Clip &x : add) tr.clips.push_back(x);
        sort_track(tr);
    }

    if (n) p.dirty = true;
    return n;
}

void ripple(Project &p, double t, double delta, int exceptTrack)
{
    for (size_t ti = 0; ti < p.tracks.size(); ti++) {
        if ((int)ti == exceptTrack) continue;
        Track &tr = p.tracks[ti];
        if (tr.locked) continue;
        for (Clip &c : tr.clips)
            if (c.pos >= t - EPS) c.pos = std::max(0.0, c.pos + delta);
        sort_track(tr);
    }
    p.dirty = true;
}

int closeGap(Project &p, double t, int trackIdx)
{
    /* The gap is from the end of whatever precedes t to the start of whatever
     * follows it, taken across every track at once so the tracks stay in
     * sync. Closing a gap on one track alone is what the trackIdx argument is
     * for, and it is not what the keyboard shortcut does. */
    double gapStart = 0, gapEnd = 1e18;
    bool any = false;

    for (size_t ti = 0; ti < p.tracks.size(); ti++) {
        if (trackIdx >= 0 && (int)ti != trackIdx) continue;
        const Track &tr = p.tracks[ti];
        for (const Clip &c : tr.clips) {
            if (c.covers(t)) return 0;              /* not in a gap        */
            if (c.end() <= t + EPS) gapStart = std::max(gapStart, c.end());
            if (c.pos >= t - EPS) { gapEnd = std::min(gapEnd, c.pos); any = true; }
        }
    }

    if (!any || gapEnd <= gapStart + EPS) return 0;
    ripple(p, gapEnd, -(gapEnd - gapStart));
    return 1;
}

double snap(const Project &p, double t, double tol, double playhead,
            const ClipRef *ignore)
{
    double best = t, bestD = tol;

    auto tryPoint = [&](double x) {
        double d = std::fabs(x - t);
        if (d < bestD) { bestD = d; best = x; }
    };

    tryPoint(0.0);
    if (playhead >= 0) tryPoint(playhead);

    for (size_t ti = 0; ti < p.tracks.size(); ti++)
        for (const Clip &c : p.tracks[ti].clips) {
            if (ignore && ignore->track == (int)ti && ignore->clip == c.id) continue;
            tryPoint(c.pos);
            tryPoint(c.end());
        }

    return best;
}

double prevEdit(const Project &p, double t)
{
    double best = 0;
    for (const Track &tr : p.tracks)
        for (const Clip &c : tr.clips) {
            if (c.pos < t - EPS) best = std::max(best, c.pos);
            if (c.end() < t - EPS) best = std::max(best, c.end());
        }
    return best;
}

double nextEdit(const Project &p, double t)
{
    double best = p.duration();
    bool any = false;
    for (const Track &tr : p.tracks)
        for (const Clip &c : tr.clips) {
            if (c.pos > t + EPS) { best = std::min(best, c.pos); any = true; }
            if (c.end() > t + EPS) { best = std::min(best, c.end()); any = true; }
        }
    return any ? best : t;
}

/* ------------------------------------------------------------------ *
 * History
 * ------------------------------------------------------------------ */

void History::reset(const Project &p)
{
    m_states.clear();
    m_states.push_back(p);
    m_at = 0;
}

void History::commit(const Project &p)
{
    if (m_at < 0) { reset(p); return; }

    /* Anything redone-past is gone the moment a new edit happens, which is
     * the behaviour every program has and the only one nobody has to think
     * about. */
    m_states.resize(m_at + 1);
    m_states.push_back(p);
    m_at = (int)m_states.size() - 1;

    if ((int)m_states.size() > LIMIT) {
        m_states.erase(m_states.begin());
        m_at--;
    }
}

bool History::undo(Project *p)
{
    if (!canUndo()) return false;
    m_at--;
    *p = m_states[m_at];
    p->dirty = true;
    return true;
}

bool History::redo(Project *p)
{
    if (!canRedo()) return false;
    m_at++;
    *p = m_states[m_at];
    p->dirty = true;
    return true;
}

} /* namespace sn */
