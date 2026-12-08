#ifndef OT_LAYOUT_GPOS_ANCHOR_HH
#define OT_LAYOUT_GPOS_ANCHOR_HH

#include "AnchorFormat1.hh"
#include "AnchorFormat2.hh"
#include "AnchorFormat3.hh"

namespace OT {
namespace Layout {
namespace GPOS_impl {

struct Anchor
{
  protected:
  union {
  struct { HBUINT16 v; } format;        /* Format identifier */
  AnchorFormat1         format1;
  AnchorFormat2         format2;
  AnchorFormat3         format3;
  } u;
  public:
  DEFINE_SIZE_UNION (2, format.v);

  bool sanitize (hb_sanitize_context_t *c) const
  {
    TRACE_SANITIZE (this);
    if (!u.format.v.sanitize (c)) return_trace (false);
    hb_barrier ();
    switch (u.format.v) {
    case 1: hb_barrier (); return_trace (u.format1.sanitize (c));
    case 2: hb_barrier (); return_trace (u.format2.sanitize (c));
    case 3: hb_barrier (); return_trace (u.format3.sanitize (c));
    default:return_trace (true);
    }
  }

  void get_anchor (hb_ot_apply_context_t *c, hb_codepoint_t glyph_id,
                   float *x, float *y) const
  {
    *x = *y = 0;
    switch (u.format.v) {
    case 1: hb_barrier (); u.format1.get_anchor (c, glyph_id, x, y); return;
    case 2: hb_barrier (); u.format2.get_anchor (c, glyph_id, x, y); return;
    case 3: hb_barrier (); u.format3.get_anchor (c, glyph_id, x, y); return;
    default:                                          return;
    }
  }

  void get_instance_anchor (hb_ot_apply_context_t *c, const hb_glyph_info_t &info,
                            hb_cursive_anchor_context_t::Type role,
                            hb_codepoint_t glyph, hb_codepoint_t base,
                            float *x, float *y) const
  {
#ifndef HB_NO_JUSTIFICATION
    const auto tatweels = c->font->glyph_tatweels (info);
    if (tatweels.native_parameters || tatweels.left || tatweels.right)
    {
      if (tatweels.native_parameters || c->font->use_native_positioning || c->font->has_nonzero_coords)
      {
        hb_cursive_anchor_context_t context{};
        context.type = role;
        context.glyph_id = glyph;
        context.base_glyph_id = base;
        context.instance_id = info.instance_id;
        context.lookup_index = c->lookup_index;
        context.subtable_index = c->subtable_index;
        hb_position_t ax, ay;
        if (c->font->get_cursive_anchor (&context, &ax, &ay))
        {
          *x = c->font->em_fscale_x (ax);
          *y = c->font->em_fscale_y (ay);
          return;
        }
      }
#ifndef HB_NO_VAR
      else if (u.format.v == 3)
      {
        const int coords[] = {(int) roundf (tatweels.left * 16384.0), (int) roundf (tatweels.right * 16384.0)};
        u.format3.get_instance_anchor (c, info.codepoint, coords, x, y);
        return;
      }
#endif
    }
#endif
    get_anchor (c, info.codepoint, x, y);
  }

  bool subset (hb_subset_context_t *c) const
  {
    TRACE_SUBSET (this);
    switch (u.format.v) {
    case 1: hb_barrier (); return_trace (bool (reinterpret_cast<Anchor *> (u.format1.copy (c->serializer))));
    case 2:
      hb_barrier ();
      if (c->plan->flags & HB_SUBSET_FLAGS_NO_HINTING)
      {
        // AnchorFormat 2 just containins extra hinting information, so
        // if hints are being dropped convert to format 1.
        return_trace (bool (reinterpret_cast<Anchor *> (u.format1.copy (c->serializer))));
      }
      return_trace (bool (reinterpret_cast<Anchor *> (u.format2.copy (c->serializer))));
    case 3: hb_barrier (); return_trace (u.format3.subset (c));
    default:return_trace (false);
    }
  }

  void collect_variation_indices (hb_collect_variation_indices_context_t *c) const
  {
    switch (u.format.v) {
    case 1: case 2:
      return;
    case 3:
      hb_barrier ();
      u.format3.collect_variation_indices (c);
      return;
    default: return;
    }
  }
};

}
}
}

#endif  // OT_LAYOUT_GPOS_ANCHOR_HH
