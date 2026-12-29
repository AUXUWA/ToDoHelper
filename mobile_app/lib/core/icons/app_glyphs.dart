import 'package:prism_ui/icons/icons.dart';

/// Vector glyph catalog designed for `prism_ui`'s `GlyphIcon` and
/// `NavigationDock` convex liquid-glass lens.
abstract final class AppGlyphs {
  // ---- Navigation Dock (5 tabs) ----
  static const remote = Glyph([
    GlyphPath('M4 7H20M4 17H20', role: GlyphRole.line),
    GlyphCircle(9, 7, 2.8),
    GlyphCircle(15, 17, 2.8),
    GlyphCircle(9, 7, 1.2, role: GlyphRole.detail, solid: true),
    GlyphCircle(15, 17, 1.2, role: GlyphRole.detail, solid: true),
  ]);

  static const calendar = Glyph([
    GlyphBox(3.5, 5, 20.5, 20.5, 3),
    GlyphPath('M8 2.8V6M16 2.8V6M3.8 10H20.2', role: GlyphRole.line),
    GlyphCircle(8.5, 14.5, 1.2, role: GlyphRole.detail, solid: true),
    GlyphCircle(12, 14.5, 1.2, role: GlyphRole.detail, solid: true),
    GlyphCircle(15.5, 14.5, 1.2, role: GlyphRole.detail, solid: true),
  ]);

  static const words = Glyph([
    GlyphPath(
      'M4 5.5C6.5 4.2 9.5 4.2 12 6C14.5 4.2 17.5 4.2 20 5.5V19C17.5 17.7 14.5 17.7 12 19.4C9.5 17.7 6.5 17.7 4 19Z',
    ),
    GlyphPath('M12 6V19.2', role: GlyphRole.detail),
  ]);

  static const ai = Glyph([
    GlyphPath(
      'M12 3.2L14.2 9.2L20.5 11.5L14.2 13.8L12 20.2L9.8 13.8L3.5 11.5L9.8 9.2Z',
    ),
    GlyphCircle(18.5, 5.5, 1.4, role: GlyphRole.detail, solid: true),
  ]);

  static const device = Glyph([
    GlyphBox(5.5, 5.5, 18.5, 18.5, 3),
    GlyphBox(9.2, 9.2, 14.8, 14.8, 1.4, role: GlyphRole.detail),
    GlyphPath(
      'M9 2.6V5.5M15 2.6V5.5M9 18.5V21.4M15 18.5V21.4M2.6 9H5.5M2.6 15H5.5M18.5 9H21.4M18.5 15H21.4',
      role: GlyphRole.line,
    ),
  ]);

  // ---- Common Action & Feature Glyphs ----
  static const sun = Glyph([
    GlyphCircle(12, 12, 4.3),
    GlyphPath(
      'M12 2.8V5.2M12 18.8V21.2M2.8 12H5.2M18.8 12H21.2M5.5 5.5L7.2 7.2M16.8 16.8L18.5 18.5M18.5 5.5L16.8 7.2M7.2 16.8L5.5 18.5',
      role: GlyphRole.line,
    ),
  ]);

  static const moon = Glyph([
    GlyphPath(
      'M19.8 14.5A7.8 7.8 0 0 1 9.5 4.2A7.8 7.8 0 1 0 19.8 14.5Z',
    ),
  ]);

  static const refresh = Glyph([
    GlyphPath(
      'M19.5 12A7.5 7.5 0 1 1 17.2 6.6',
      role: GlyphRole.line,
    ),
    GlyphPolyline([
      GlyphVertex(14.5, 6.8),
      GlyphVertex(18.2, 6.8),
      GlyphVertex(18.2, 3.2),
    ], role: GlyphRole.line),
  ]);

  static const plus = Glyph([
    GlyphPath('M12 5V19M5 12H19', role: GlyphRole.line),
  ]);

  static const trash = Glyph([
    GlyphPath('M4.5 7H19.5M9.5 7V4.8H14.5V7', role: GlyphRole.line),
    GlyphPath('M6.8 7L7.6 19.6H16.4L17.2 7', role: GlyphRole.line),
  ]);

  static const play = Glyph([
    GlyphPolyline([
      GlyphVertex(7.5, 5.2, 1.2),
      GlyphVertex(18.5, 12, 1.2),
      GlyphVertex(7.5, 18.8, 1.2),
    ], closed: true),
  ]);

  static const pause = Glyph([
    GlyphBox(6.5, 5, 10.2, 19, 1.4),
    GlyphBox(13.8, 5, 17.5, 19, 1.4),
  ]);

  static const skip = Glyph([
    GlyphPolyline([
      GlyphVertex(5.5, 6.2, 1.0),
      GlyphVertex(14.5, 12, 1.0),
      GlyphVertex(5.5, 17.8, 1.0),
    ], closed: true),
    GlyphPath('M17.5 6V18', role: GlyphRole.line),
  ]);

  static const timer = Glyph([
    GlyphCircle(12, 13.2, 7.2),
    GlyphPath('M9.5 3H14.5M12 13.2V9.2M12 13.2L15 15', role: GlyphRole.line),
  ]);

  static const weather = Glyph([
    GlyphCircle(15.5, 8.2, 3.0),
    GlyphPath(
      'M7.5 18.5H16.8A3.4 3.4 0 0 0 17.2 11.8A4.8 4.8 0 0 0 8 10.6A3.6 3.6 0 0 0 7.5 18.5Z',
    ),
  ]);

  static const wifi = Glyph([
    GlyphPath('M3.8 9.2A12 12 0 0 1 20.2 9.2', role: GlyphRole.line),
    GlyphPath('M7 12.8A7.5 7.5 0 0 1 17 12.8', role: GlyphRole.line),
    GlyphPath('M10 16.2A3.2 3.2 0 0 1 14 16.2', role: GlyphRole.line),
    GlyphCircle(12, 19.2, 1.3, role: GlyphRole.detail, solid: true),
  ]);

  static const globe = Glyph([
    GlyphCircle(12, 12, 8.6),
    GlyphOval(8.4, 3.4, 15.6, 20.6, role: GlyphRole.detail),
    GlyphPath('M3.4 12H20.6', role: GlyphRole.detail),
  ]);

  static const home = Glyph([
    GlyphPath(
      'M4.5 10.8L12 4.5L19.5 10.8V19.5H14.5V14H9.5V19.5H4.5Z',
    ),
  ]);

  static const speaker = Glyph([
    GlyphPath('M4.5 9.5H8.5L13.5 5.5V18.5L8.5 14.5H4.5Z'),
    GlyphPath('M16.5 9.2A4.2 4.2 0 0 1 16.5 14.8', role: GlyphRole.line),
    GlyphPath('M19 6.8A7.5 7.5 0 0 1 19 17.2', role: GlyphRole.line),
  ]);

  static const send = Glyph([
    GlyphPolyline([
      GlyphVertex(4, 11.5, 0.8),
      GlyphVertex(20, 4.5, 0.8),
      GlyphVertex(13.5, 20, 0.8),
      GlyphVertex(11.2, 13.2, 0.4),
    ], closed: true),
  ]);

  static const star = Glyph([
    GlyphPath(
      'M12 3.8L14.5 9L20.2 9.8L16 13.8L17 19.5L12 16.8L7 19.5L8 13.8L3.8 9.8L9.5 9Z',
    ),
  ]);

  static const monitor = Glyph([
    GlyphBox(3, 4.2, 21, 16.5, 2.5),
    GlyphPath('M8.5 20H15.5M12 16.5V20', role: GlyphRole.line),
  ]);

  static const power = Glyph([
    GlyphPath('M12 3.5V11.5', role: GlyphRole.line),
    GlyphPath('M7.2 6.8A7.2 7.2 0 1 0 16.8 6.8', role: GlyphRole.line),
  ]);

  static const palette = Glyph([
    GlyphCircle(12, 12, 8.6),
    GlyphCircle(9, 9.5, 1.3, role: GlyphRole.detail, solid: true),
    GlyphCircle(14.8, 9.2, 1.3, role: GlyphRole.detail, solid: true),
    GlyphCircle(8.8, 14.4, 1.3, role: GlyphRole.detail, solid: true),
  ]);

  static const location = Glyph([
    GlyphPath(
      'M12 20.5C12 20.5 18 14.8 18 10A6 6 0 1 0 6 10C6 14.8 12 20.5 12 20.5Z',
    ),
    GlyphCircle(12, 10, 2.2, role: GlyphRole.detail),
  ]);

  static const edit = Glyph([
    GlyphPath('M4.5 19.5L8.2 18.6L18.8 8L16 5.2L5.4 15.8Z'),
  ]);

  static const clock = Glyph([
    GlyphCircle(12, 12, 8.6),
    GlyphPath('M12 7.2V12L15.4 14', role: GlyphRole.line),
  ]);

  static const grid = Glyph([
    GlyphBox(4, 4, 10.5, 10.5, 2),
    GlyphBox(13.5, 4, 20, 10.5, 2),
    GlyphBox(4, 13.5, 10.5, 20, 2),
    GlyphBox(13.5, 13.5, 20, 20, 2),
  ]);

  static const list = Glyph([
    GlyphPath('M9 6.5H20M9 12H20M9 17.5H20', role: GlyphRole.line),
    GlyphCircle(5, 6.5, 1.3, role: GlyphRole.detail, solid: true),
    GlyphCircle(5, 12, 1.3, role: GlyphRole.detail, solid: true),
    GlyphCircle(5, 17.5, 1.3, role: GlyphRole.detail, solid: true),
  ]);
}
