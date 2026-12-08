#include "hb.hh"

#if !defined(HB_NO_JUSTIFICATION) && !defined(HB_NO_OT_SHAPE)
#include "hb-ot-layout-jtst-context.hh"
#include "hb-font.hh"
#include "hb-ot-layout-gdef-table.hh"
#include "hb-ot-layout.hh"

namespace OT {

int64_t
JustificationContext::getWidth (const hb_buffer_t *positioned)
{
  int64_t width = 0;
  for (unsigned i = 0; i < positioned->len; i++)
    width += positioned->pos[i].x_advance;
  return width;
}

static void
resolve_limits (GlyphExpansion &e, hb_font_t *font, const hb_glyph_info_t &info, bool stretch)
{
  if (!(stretch ? e.stretchIsAbsolute : e.shrinkIsAbsolute)) return;
  const auto current = font->glyph_tatweels (info);
  e.MinLeftTatweel -= current.left;
  e.MinRightTatweel -= current.right;
  e.MinLeftTatweel = stretch ? hb_max (0.f, e.MinLeftTatweel) : hb_min (0.f, e.MinLeftTatweel);
  e.MinRightTatweel = stretch ? hb_max (0.f, e.MinRightTatweel) : hb_min (0.f, e.MinRightTatweel);
  e.MaxLeftTatweel -= current.left + e.MinLeftTatweel;
  e.MaxRightTatweel -= current.right + e.MinRightTatweel;
}

void
JustificationContext::remapCandidates ()
{
  // A normal multiple or ligature substitution in the same step may move
  // or consume a recorded occurrence before allocation.
  for (unsigned i = 0; i < candidates.length; i++)
  {
    auto &e = candidates[i];
    auto matches = [&] (const hb_glyph_info_t &info) {
      return info.cluster == e.sourceCluster &&
             (info.codepoint == e.sourceGlyph || info.codepoint == e.substitute);
    };
    if (e.index < buffer->len && matches (buffer->info[e.index])) continue;
    e.index = buffer->len;
    for (unsigned j = 0; j < buffer->len; j++)
      if (matches (buffer->info[j]))
      {
        if (e.index != buffer->len) { e.index = buffer->len; break; }
        e.index = j;
      }
  }
}

void
JustificationContext::justify (int64_t &diff, bool lastStep)
{
  if (!candidates.length || !diff) return;
  const int sign = diff > 0 ? 1 : -1;
  int64_t width = targetWidth - diff;

  // Save the pre-edit instances in record order. Repeated indices are legal.
  hb_vector_t<hb_glyph_info_t> saved;
  hb_vector_t<unsigned> expandable;
  const unsigned count = candidates.length;
  if (!saved.alloc (count) || !expandable.alloc (count))
  { buffer->successful = false; return; }
  for (unsigned first = 0; first < count;)
  {
    unsigned end = first + 1;
    if (candidates[first].startEndLig == StartEndLig::Start)
    {
      while (end < count && candidates[end].startEndLig != StartEndLig::End &&
                            candidates[end].startEndLig != StartEndLig::EndKashida)
        end++;
      if (end == count) break;
      end++;
    }

    bool missing = false;
    for (unsigned i = first; i < end; i++) missing |= candidates[i].index >= buffer->len;
    if (missing) { first = end; continue; }
    saved.clear ();
    bool changed = false, has_capacity = false;
    for (unsigned i = first; i < end; i++)
    {
      auto &e = candidates[i];
      auto &info = buffer->info[e.index];
      saved.push (info);
      resolve_limits (e, font, info, sign > 0);
      if (info.codepoint != e.substitute)
      {
        changed = true;
        info.codepoint = e.substitute;
        buffer->digest.add (e.substitute);
        unsigned props = _hb_glyph_info_get_glyph_props (&info) | HB_OT_LAYOUT_GLYPH_PROPS_SUBSTITUTED;
        const auto &gdef = *font->face->table.GDEF;
        if (gdef.table->has_glyph_classes ())
          props = (props & HB_OT_LAYOUT_GLYPH_PROPS_PRESERVE) | gdef.get_glyph_props (info.codepoint);
        _hb_glyph_info_set_glyph_props (&info, props);
      }
      if (e.MinLeftTatweel || e.MinRightTatweel)
      {
        if (!font->add_glyph_tatweels (info, e.MinLeftTatweel, e.MinRightTatweel))
        { buffer->successful = false; return; }
        changed |= info.instance_id != saved.tail ().instance_id;
      }
      has_capacity |= e.MaxLeftTatweel || e.MaxRightTatweel;
    }

    const int64_t minimum = changed ? positionedWidth () : width;
    bool fits = sign * (targetWidth - minimum) >= 0;
    if (fits && sign * (minimum - width) < 0)
    {
      // A narrower alternate can be useful in a stretch step if its full
      // extension recovers the loss (and conversely when shrinking).
      fits = false;
      if (has_capacity)
      {
        hb_vector_t<hb_glyph_info_t> minima;
        if (!minima.alloc (end - first)) { buffer->successful = false; return; }
        for (unsigned i = first; i < end; i++)
        {
          auto &e = candidates[i];
          auto &info = buffer->info[e.index];
          minima.push (info);
          if ((e.MaxLeftTatweel || e.MaxRightTatweel) &&
              !font->add_glyph_tatweels (info, e.MaxLeftTatweel, e.MaxRightTatweel))
          { buffer->successful = false; return; }
        }
        fits = sign * (positionedWidth () - width) >= 0;
        for (unsigned i = end; i-- > first;)
          buffer->info[candidates[i].index] = minima[i - first];
      }
    }
    if (fits)
    {
      width = minimum;
      for (unsigned i = first; i < end; i++)
        if (candidates[i].MaxLeftTatweel || candidates[i].MaxRightTatweel)
          expandable.push (i);
    }
    else
      for (unsigned i = end; i-- > first;)
        buffer->info[candidates[i].index] = saved[i - first];
    if (unlikely (!buffer->successful)) return;
    first = end;
  }

  diff = targetWidth - width;
  if (!expandable.length || !diff) return;
  if (!lastStep && sign * diff == 1) { withinRounding = true; return; }

  // Measure all optional adjustments together. Restoring the minima before
  // each trial avoids accumulating rounding and handles repeated indices.
  saved.clear ();
  for (auto i : expandable) saved.push (buffer->info[candidates[i].index]);
  auto set_ratio = [&] (double ratio) {
    for (unsigned j = 0; j < expandable.length; j++)
      buffer->info[candidates[expandable[j]].index] = saved[j];
    if (ratio)
      for (auto i : expandable)
      {
        auto &e = candidates[i];
        if (!font->add_glyph_tatweels (buffer->info[e.index],
                                       ratio * e.MaxLeftTatweel, ratio * e.MaxRightTatweel))
          return false;
      }
    return true;
  };

  if (!set_ratio (1)) { buffer->successful = false; return; }
  const int64_t full = positionedWidth ();
  const int64_t capacity = sign * (full - width);
  const int64_t budget = sign * diff;
  if (capacity <= 0) { set_ratio (0); return; }
  if (capacity <= budget) { diff = targetWidth - full; return; }

  // Share a fixed grid of intermediate instances across lines. Native font
  // callbacks may draw a new outline for every distinct pair of coordinates.
  constexpr int subdivisions = 64;
  int low = 0, high = subdivisions, last = high;
  int64_t low_gain = 0, high_gain = capacity;
  for (unsigned attempt = 0; attempt < 8 && high - low > 1 && low_gain < budget; attempt++)
  {
    double fraction = double (budget - low_gain) / (high_gain - low_gain);
    last = hb_clamp (low + (int) round (fraction * (high - low)), low + 1, high - 1);
    if (!set_ratio (double (last) / subdivisions)) { buffer->successful = false; return; }
    const int64_t gain = sign * (positionedWidth () - width);
    if (unlikely (!buffer->successful)) return;
    if (gain <= budget)
    {
      if (gain < low_gain) break;
      low = last;
      low_gain = gain;
      if (budget - gain <= 1) break;
    }
    else
    {
      high = last;
      high_gain = gain;
    }
  }
  double best = double (low) / subdivisions;
  double applied = double (last) / subdivisions;
  // A large capacity can put even the first grid point beyond a small
  // target. Probe inside that interval rather than losing the opportunity.
  if (lastStep && !low && budget * subdivisions < capacity && high_gain > 0)
  {
    const double estimate = (double (high) / subdivisions) * (double (budget) / high_gain);
    int exponent;
    (void) frexp (estimate, &exponent);
    applied = ldexp (0.5, exponent);
    if (!set_ratio (applied)) { buffer->successful = false; return; }
    const int64_t gain = sign * (positionedWidth () - width);
    if (gain >= 0 && gain <= budget) { best = applied; low_gain = gain; }
  }
  if (applied != best && !set_ratio (best)) { buffer->successful = false; return; }
  diff -= sign * low_gain;
  withinRounding = sign * diff <= 1;
}

} /* namespace OT */

#endif
