/*
 * Copyright (c) 2015-2020 DigitalKhatt contributors
 */

#ifndef HB_OT_LAYOUT_JTST_CONTEXT_HH
#define HB_OT_LAYOUT_JTST_CONTEXT_HH



#include <vector>

#include "hb.hh"
//#include "hb-ot-layout-jtst-table.hh"




namespace OT {

enum class StartEndLig { StartEnd, Start, End, EndKashida };

struct GlyphExpansion
{
  unsigned int index = 0;
  float MinLeftTatweel = 0.0;
  float MaxLeftTatweel = 0.0;
  float MinRightTatweel = 0.0;
  float MaxRightTatweel = 0.0;
  int weight = 1;
  int level = 0;
  StartEndLig startEndLig;
  bool shrinkIsAbsolute = false;
  bool stretchIsAbsolute = true;
};

class JustificationContext
{
  public:
  /*
  const int MINSPACEWIDTH = 50;
  const int SPACEWIDTH = 75;
  const int MAXSPACEWIDTH = 100;*/


  std::vector<GlyphExpansion> GlyphsToExtend;
  std::vector<unsigned int> Substitutes;
  //std::unordered_map<unsigned int, GlyphExpansion> Expansions;
  int totalWeight = 0;

  JustificationContext (hb_font_t *font);

  void clear ()
  {
    GlyphsToExtend.clear ();
    Substitutes.clear ();
    //Expansions.clear ();
    totalWeight = 0;
  }

  int getWidth (hb_buffer_t *buffer, int *minLineWidth = nullptr);
  void justify (int& diff, hb_buffer_t *buffer, hb_glyph_position_t *glyph_pos);

  private:
  hb_font_t *font;
  //int minSpace;
  //int defaultSpace;
  
};



} /* namespace OT */

#endif /* HB_OT_LAYOUT_JTST_CONTEXT_HH */
