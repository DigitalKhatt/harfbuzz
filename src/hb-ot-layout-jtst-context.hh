/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 */

#ifndef HB_OT_LAYOUT_JTST_CONTEXT_HH
#define HB_OT_LAYOUT_JTST_CONTEXT_HH

#include "hb.hh"
#include <vector>

struct hb_ot_shape_context_t;
struct hb_justify_range_t;

namespace OT {
struct hb_ot_apply_context_t;
struct hb_ot_layout_lookup_accelerator_t;
namespace Layout {
namespace GSUB_impl { struct JustParams; }
namespace GPOS_impl { struct PosLookup; }
}

enum class StartEndLig { StartEnd, Start, End, EndKashida };

struct GlyphExpansion
{
  unsigned int index = 0;
  hb_codepoint_t sourceGlyph = 0;
  unsigned sourceCluster = 0;
  float MinLeftTatweel = 0.0;
  float MaxLeftTatweel = 0.0;
  float MinRightTatweel = 0.0;
  float MaxRightTatweel = 0.0;
  hb_codepoint_t substitute = 0;
  StartEndLig startEndLig;
  bool shrinkIsAbsolute = false;
  bool stretchIsAbsolute = true;
};

class JustificationContext
{
  public:
  explicit JustificationContext (const hb_ot_shape_context_t &shape);
  ~JustificationContext ();
  void position_line (const hb_justify_range_t &target);
  void collect (const hb_ot_apply_context_t &c, const Layout::GSUB_impl::JustParams &params);
  bool apply_lookup (hb_ot_apply_context_t *c, const Layout::GPOS_impl::PosLookup &lookup,
                     const hb_ot_layout_lookup_accelerator_t &accel, unsigned ordinal);
  hb_mask_t lookup_mask (unsigned lookup, hb_mask_t planned) const
  {
    return lookup < positioningMasks.size () && positioningMasks[lookup] != ~hb_mask_t (0)
           ? positioningMasks[lookup] : planned;
  }

  private:
  std::vector<GlyphExpansion> candidates;
  void clear ()
  {
    candidates.clear ();
  }

  static int64_t getWidth (const hb_buffer_t *positioned);
  int64_t positionedWidth (const int64_t *beforeAfterGsub = nullptr);
  void remapCandidates ();
  void justify (int64_t &diff, bool lastStep);

  // Successful GPOS lookup positions are stable while only glyph instances
  // change. Each replay still executes the positioning with the trial instances.
  bool trackingMatches (hb_buffer_t *b) const { return b == trial && track; }
  void enablePositioning (unsigned lookup, hb_mask_t mask)
  {
    if (lookup < positioningMasks.size ()) positioningMasks[lookup] = mask;
  }
  bool withinRounding = false;
  bool replay = false;
  struct Match { unsigned lookup, index; };
  std::vector<Match> matches;
  unsigned cursor = 0;
  void invalidateMatches ()
  {
    topology.clear ();
    for (auto &entry : recentWidths) entry.input.clear ();
  }

  struct MeasuredWidth
  {
    std::vector<hb_glyph_info_t> input;
    int64_t width = 0;
    unsigned scratchFlags = 0;
  };
  MeasuredWidth recentWidths[8];
  unsigned nextWidth = 0;
  std::vector<hb_mask_t> positioningMasks;
  bool track = false;
  std::vector<hb_glyph_info_t> topology;
  int64_t targetWidth = 0;
  const hb_ot_shape_context_t &shape;
  hb_font_t *font;
  hb_buffer_t *buffer;
  hb_buffer_t *trial = nullptr;
};

} /* namespace OT */

#endif /* HB_OT_LAYOUT_JTST_CONTEXT_HH */
