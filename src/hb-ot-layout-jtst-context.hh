/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 */

#ifndef HB_OT_LAYOUT_JTST_CONTEXT_HH
#define HB_OT_LAYOUT_JTST_CONTEXT_HH

#include "hb.hh"
#include "hb-ot-map.hh"

struct hb_ot_shape_context_t;
struct hb_justify_range_t;

namespace OT {
struct hb_ot_apply_context_t;
struct JTST;
struct JtstStep;
namespace Layout {
namespace GSUB_impl { struct JustParams; }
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
  HB_INTERNAL void justify_line (const hb_justify_range_t &target);
  void collect (const hb_ot_apply_context_t &c, const Layout::GSUB_impl::JustParams &params);

  private:
  hb_vector_t<GlyphExpansion> candidates;
  void clear ()
  {
    candidates.clear ();
  }

  static int64_t getWidth (const hb_buffer_t *positioned);
  int64_t positionedWidth (const int64_t *beforeAfterGsub = nullptr);
  void remapCandidates ();
  void justify (int64_t &diff, bool lastStep);

  HB_INTERNAL bool preparePositioning (const JTST &jtst);
  HB_INTERNAL bool addPositioningStep (const JtstStep &step);
  HB_INTERNAL bool positionGlyphs (hb_buffer_t *line) const;
  bool hadGpos;
  hb_vector_t<hb_ot_map_t::lookup_map_t> plannedLookups;
  hb_vector_t<hb_ot_map_t::stage_map_t> plannedStages;
  bool withinRounding = false;

  struct MeasuredWidth
  {
    hb_vector_t<hb_glyph_info_t> input;
    int64_t width = 0;
    unsigned scratchFlags = 0;
  };
  MeasuredWidth recentWidths[8];
  unsigned nextWidth = 0;
  bool cacheWidths = false;
  int64_t targetWidth = 0;
  const hb_ot_shape_context_t &shape;
  hb_font_t *font;
  hb_buffer_t *buffer;
  hb_buffer_t *trial = nullptr;
};

} /* namespace OT */

#endif /* HB_OT_LAYOUT_JTST_CONTEXT_HH */
