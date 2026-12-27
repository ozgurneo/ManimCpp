// Manim's TexFontTemplates (utils/tex_templates.py, 0.22.1): name, tex_compiler, output_format, preamble, post_doc_commands.
// Generated from the Python module; the documentclass and the placeholder are TexTemplate's defaults.
struct FontTemplate { const char* name; const char* tex_compiler; const char* output_format; const char* preamble; const char* post_doc_commands; };
static const FontTemplate kFontTemplates[] = {
    {"american_typewriter", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{American Typewriter}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"antykwa", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[OT4,OT1]{fontenc}\n"
        "\\usepackage{txfonts}\n"
        "\\usepackage[upright]{txgreeks}\n"
        "\\usepackage{antpolt}\n"
        "\\usepackage[defaultmathsizes,nolessnomore]{mathastext}\n",
        ""},
    {"apple_chancery", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Apple Chancery}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"auriocus_kalligraphicus", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{aurical}\n"
        "\\renewcommand{\\rmdefault}{AuriocusKalligraphicus}\n"
        "\\usepackage[symbolgreek]{mathastext}\n",
        ""},
    {"baskervald_adf_fourier", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[upright]{fourier}\n"
        "\\usepackage{baskervald}\n"
        "\\usepackage[defaultmathsizes,noasterisk]{mathastext}\n",
        ""},
    {"baskerville_it", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Baskerville}\n"
        "\\usepackage[defaultmathsizes,italic]{mathastext}\n",
        ""},
    {"biolinum", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{libertine}\n"
        "\\renewcommand{\\familydefault}{\\sfdefault}\n"
        "\\usepackage[greek=n,biolinum]{libgreek}\n"
        "\\usepackage[noasterisk,defaultmathsizes]{mathastext}\n",
        ""},
    {"brushscriptx", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{pxfonts}\n"
        "%\\usepackage{pbsi}\n"
        "\\renewcommand{\\rmdefault}{pbsi}\n"
        "\\renewcommand{\\mddefault}{xl}\n"
        "\\renewcommand{\\bfdefault}{xl}\n"
        "\\usepackage[defaultmathsizes,noasterisk]{mathastext}\n",
        "\\boldmath\n"},
    {"chalkboard_se", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Chalkboard SE}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"chalkduster", "lualatex", ".pdf",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Chalkduster}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"comfortaa", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[default]{comfortaa}\n"
        "\\usepackage[LGRgreek,defaultmathsizes,noasterisk]{mathastext}\n"
        "\\let\\varphi\\phi\n"
        "\\linespread{1.06}\n",
        ""},
    {"comic_sans", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Comic Sans MS}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"droid_sans", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[default]{droidsans}\n"
        "\\usepackage[LGRgreek]{mathastext}\n"
        "\\let\\varepsilon\\epsilon\n",
        ""},
    {"droid_sans_it", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[default]{droidsans}\n"
        "\\usepackage[LGRgreek,defaultmathsizes,italic]{mathastext}\n"
        "\\let\\varphi\\phi\n",
        ""},
    {"droid_serif", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[default]{droidserif}\n"
        "\\usepackage[LGRgreek]{mathastext}\n"
        "\\let\\varepsilon\\epsilon\n",
        ""},
    {"droid_serif_px_it", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{pxfonts}\n"
        "\\usepackage[default]{droidserif}\n"
        "\\usepackage[LGRgreek,defaultmathsizes,italic,basic]{mathastext}\n"
        "\\let\\varphi\\phi\n",
        ""},
    {"ecf_augie", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\renewcommand\\familydefault{fau} % emerald package\n"
        "\\usepackage[defaultmathsizes,eulergreek]{mathastext}\n",
        ""},
    {"ecf_jd", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage{txfonts}\n"
        "\\usepackage[upright]{txgreeks}\n"
        "\\renewcommand\\familydefault{fjd} % emerald package\n"
        "\\usepackage{mathastext}\n",
        "\\mathversion{bold}\n"},
    {"ecf_skeetch", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\DeclareFontFamily{T1}{fsk}{}\n"
        "\\DeclareFontShape{T1}{fsk}{m}{n}{<->s*[1.315] fskmw8t}{}\n"
        "\\renewcommand\\rmdefault{fsk}\n"
        "\\usepackage[noendash,defaultmathsizes,nohbar,defaultimath]{mathastext}\n",
        ""},
    {"ecf_tall_paul", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\DeclareFontFamily{T1}{ftp}{}\n"
        "\\DeclareFontShape{T1}{ftp}{m}{n}{\n"
        "    <->s*[1.4] ftpmw8t\n"
        "}{} % increase size by factor 1.4\n"
        "\\renewcommand\\familydefault{ftp} % emerald package\n"
        "\\usepackage[symbol]{mathastext}\n"
        "\\let\\infty\\inftypsy\n",
        ""},
    {"ecf_webster", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage{txfonts}\n"
        "\\usepackage[upright]{txgreeks}\n"
        "\\renewcommand\\familydefault{fwb} % emerald package\n"
        "\\usepackage{mathastext}\n"
        "\\renewcommand{\\int}{\\intop\\limits}\n"
        "\\linespread{1.5}\n",
        "\n"
        "\\mathversion{bold}\n"},
    {"electrum_adf", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[LGRgreek,basic,defaultmathsizes]{mathastext}\n"
        "\\usepackage[lf]{electrum}\n"
        "\\Mathastext\n"
        "\\let\\varphi\\phi\n",
        ""},
    {"epigrafica", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[LGR,OT1]{fontenc}\n"
        "\\usepackage{epigrafica}\n"
        "\\usepackage[basic,LGRgreek,defaultmathsizes]{mathastext}\n"
        "\\let\\varphi\\phi\n"
        "\\linespread{1.2}\n",
        ""},
    {"fourier_utopia", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[upright]{fourier}\n"
        "\\usepackage{mathastext}\n",
        ""},
    {"french_cursive", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[default]{frcursive}\n"
        "\\usepackage[eulergreek,noplusnominus,noequal,nohbar,%\n"
        "nolessnomore,noasterisk]{mathastext}\n",
        ""},
    {"gfs_bodoni", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\renewcommand{\\rmdefault}{bodoni}\n"
        "\\usepackage[LGRgreek]{mathastext}\n"
        "\\let\\varphi\\phi\n"
        "\\linespread{1.06}\n",
        ""},
    {"gfs_didot", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\renewcommand\\rmdefault{udidot}\n"
        "\\usepackage[LGRgreek,defaultmathsizes,italic]{mathastext}\n"
        "\\let\\varphi\\phi\n",
        ""},
    {"gfs_neoHellenic", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\renewcommand{\\rmdefault}{neohellenic}\n"
        "\\usepackage[LGRgreek]{mathastext}\n"
        "\\let\\varphi\\phi\n"
        "\\linespread{1.06}\n",
        ""},
    {"gnu_freesans_tx", "xelatex", ".pdf",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\usepackage{txfonts}  %\\let\\mathbb=\\varmathbb\n"
        "\\setmainfont[ExternalLocation,\n"
        "                Mapping=tex-text,\n"
        "                BoldFont=FreeSerifBold,\n"
        "                ItalicFont=FreeSerifItalic,\n"
        "                BoldItalicFont=FreeSerifBoldItalic]{FreeSerif}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"gnu_freeserif_freesans", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[ExternalLocation,\n"
        "                Mapping=tex-text,\n"
        "                BoldFont=FreeSerifBold,\n"
        "                ItalicFont=FreeSerifItalic,\n"
        "                BoldItalicFont=FreeSerifBoldItalic]{FreeSerif}\n"
        "\\setsansfont[ExternalLocation,\n"
        "                Mapping=tex-text,\n"
        "                BoldFont=FreeSansBold,\n"
        "                ItalicFont=FreeSansOblique,\n"
        "                BoldItalicFont=FreeSansBoldOblique,\n"
        "                Scale=MatchLowercase]{FreeSans}\n"
        "\\renewcommand{\\familydefault}{lmss}\n"
        "\\usepackage[LGRgreek,defaultmathsizes,noasterisk]{mathastext}\n"
        "\\renewcommand{\\familydefault}{\\sfdefault}\n"
        "\\Mathastext\n"
        "\\let\\varphi\\phi % no `var' phi in LGR encoding\n"
        "\\renewcommand{\\familydefault}{\\rmdefault}\n",
        ""},
    {"helvetica_fourier_it", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[scaled]{helvet}\n"
        "\\usepackage{fourier}\n"
        "\\renewcommand{\\rmdefault}{phv}\n"
        "\\usepackage[italic,defaultmathsizes,noasterisk]{mathastext}\n",
        ""},
    {"latin_modern_tw_it", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[variablett,nomath]{lmodern}\n"
        "\\renewcommand{\\familydefault}{\\ttdefault}\n"
        "\\usepackage[frenchmath]{mathastext}\n"
        "\\linespread{1.08}\n",
        ""},
    {"latin_modern_tw", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[variablett]{lmodern}\n"
        "\\renewcommand{\\rmdefault}{\\ttdefault}\n"
        "\\usepackage[LGRgreek]{mathastext}\n"
        "\\MTgreekfont{lmtt} % no lgr lmvtt, so use lgr lmtt\n"
        "\\Mathastext\n"
        "\\let\\varepsilon\\epsilon % only \\varsigma in LGR\n",
        ""},
    {"libertine", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{libertine}\n"
        "\\usepackage[greek=n]{libgreek}\n"
        "\\usepackage[noasterisk,defaultmathsizes]{mathastext}\n",
        ""},
    {"libris_adf_fourier", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage[upright]{fourier}\n"
        "\\usepackage{libris}\n"
        "\\renewcommand{\\familydefault}{\\sfdefault}\n"
        "\\usepackage[noasterisk]{mathastext}\n",
        ""},
    {"minion_pro_myriad_pro", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage{txfonts}\n"
        "\\usepackage[upright]{txgreeks}\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Minion Pro}\n"
        "\\setsansfont[Mapping=tex-text,Scale=MatchUppercase]{Myriad Pro}\n"
        "\\renewcommand\\familydefault\\sfdefault\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n"
        "\\renewcommand\\familydefault\\rmdefault\n",
        ""},
    {"minion_pro_tx", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage{txfonts}\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Minion Pro}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"new_century_schoolbook", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{newcent}\n"
        "\\usepackage[symbolgreek]{mathastext}\n"
        "\\linespread{1.1}\n",
        ""},
    {"new_century_schoolbook_px", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{pxfonts}\n"
        "\\usepackage{newcent}\n"
        "\\usepackage[symbolgreek,defaultmathsizes]{mathastext}\n"
        "\\linespread{1.06}\n",
        ""},
    {"noteworthy_light", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Noteworthy Light}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"palatino", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{palatino}\n"
        "\\usepackage[symbolmax,defaultmathsizes]{mathastext}\n",
        ""},
    {"papyrus", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Papyrus}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"romande_adf_fourier_it", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{fourier}\n"
        "\\usepackage{romande}\n"
        "\\usepackage[italic,defaultmathsizes,noasterisk]{mathastext}\n"
        "\\renewcommand{\\itshape}{\\swashstyle}\n",
        ""},
    {"slitex", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{tpslifonts}\n"
        "\\usepackage[eulergreek,defaultmathsizes]{mathastext}\n"
        "\\MTEulerScale{1.06}\n"
        "\\linespread{1.2}\n",
        ""},
    {"times_fourier_it", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage{fourier}\n"
        "\\renewcommand{\\rmdefault}{ptm}\n"
        "\\usepackage[italic,defaultmathsizes,noasterisk]{mathastext}\n",
        ""},
    {"urw_avant_garde", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{avant}\n"
        "\\renewcommand{\\familydefault}{\\sfdefault}\n"
        "\\usepackage[symbolgreek,defaultmathsizes]{mathastext}\n",
        ""},
    {"urw_zapf_chancery", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\DeclareFontFamily{T1}{pzc}{}\n"
        "\\DeclareFontShape{T1}{pzc}{mb}{it}{<->s*[1.2] pzcmi8t}{}\n"
        "\\DeclareFontShape{T1}{pzc}{m}{it}{<->ssub * pzc/mb/it}{}\n"
        "\\DeclareFontShape{T1}{pzc}{mb}{sl}{<->ssub * pzc/mb/it}{}\n"
        "\\DeclareFontShape{T1}{pzc}{m}{sl}{<->ssub * pzc/mb/sl}{}\n"
        "\\DeclareFontShape{T1}{pzc}{m}{n}{<->ssub * pzc/mb/it}{}\n"
        "\\usepackage{chancery}\n"
        "\\usepackage{mathastext}\n"
        "\\linespread{1.05}",
        "\n"
        "\\boldmath\n"},
    {"venturis_adf_fourier_it", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage{fourier}\n"
        "\\usepackage[lf]{venturis}\n"
        "\\usepackage[italic,defaultmathsizes,noasterisk]{mathastext}\n",
        ""},
    {"verdana_it", "xelatex", ".xdv",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[no-math]{fontspec}\n"
        "\\setmainfont[Mapping=tex-text]{Verdana}\n"
        "\\usepackage[defaultmathsizes,italic]{mathastext}\n",
        ""},
    {"vollkorn_fourier_it", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage{fourier}\n"
        "\\usepackage{vollkorn}\n"
        "\\usepackage[italic,nohbar]{mathastext}\n",
        ""},
    {"vollkorn", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\usepackage[T1]{fontenc}\n"
        "\\usepackage{txfonts}\n"
        "\\usepackage[upright]{txgreeks}\n"
        "\\usepackage{vollkorn}\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n",
        ""},
    {"zapf_chancery", "latex", ".dvi",
        "\n"
        "\\usepackage[english]{babel}\n"
        "\\usepackage{amsmath}\n"
        "\\usepackage{amssymb}\n"
        "\n"
        "\n"
        "\\DeclareFontFamily{T1}{pzc}{}\n"
        "\\DeclareFontShape{T1}{pzc}{mb}{it}{<->s*[1.2] pzcmi8t}{}\n"
        "\\DeclareFontShape{T1}{pzc}{m}{it}{<->ssub * pzc/mb/it}{}\n"
        "\\usepackage{chancery} % = \\renewcommand{\\rmdefault}{pzc}\n"
        "\\renewcommand\\shapedefault\\itdefault\n"
        "\\renewcommand\\bfdefault\\mddefault\n"
        "\\usepackage[defaultmathsizes]{mathastext}\n"
        "\\linespread{1.05}\n",
        ""},
};
