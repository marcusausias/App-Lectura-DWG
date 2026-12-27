#include "dwgcore/pdf.h"

#include <zlib.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace dwgcore {
namespace {

// Las coordenadas se escriben como enteros en centésimas de punto y se deja que
// el propio PDF las reescale. Son unas 3 milésimas de milímetro en el papel: de
// sobra para ampliar, y un entero ocupa menos y se escribe más rápido que un
// número con decimales.
constexpr double kUnitsPerPoint = 100.0;

// Detalle más fino que se conserva, en esas mismas unidades: media décima de
// punto, menos de la octava parte de un píxel de la pantalla del móvil. Lo que
// no llega a eso se reduce a un punto.
constexpr double kDetail = 5.0;

// Un trazo con decenas de miles de tramos atasca a algunos lectores de PDF, así
// que se pinta por tandas.
constexpr int kMaxOpsPerStroke = 500;

// Por debajo de esta altura, en puntos, un texto no se lee ni ampliando.
constexpr double kMinTextHeight = 1.0;
constexpr double kMaxTextHeight = 20000.0;
constexpr double kLineSpacing = 1.66;  // El mismo que se usa en pantalla.

constexpr double kPi = 3.14159265358979323846;

// Anchura de los caracteres 32 a 126 de Helvetica, en milésimas del cuerpo.
constexpr short kHelvetica[95] = {
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,
    1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
    667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,
    333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,
    556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584};

double textWidth(const std::string& ansi) {
  double total = 0.0;
  for (const char c : ansi) {
    const unsigned char code = static_cast<unsigned char>(c);
    total += code >= 32 && code <= 126 ? kHelvetica[code - 32] : 556;
  }
  return total / 1000.0;
}

// Siguiente carácter de un texto UTF-8, o 0xFFFD si la secuencia no es válida.
uint32_t nextCodePoint(const std::string& text, size_t& at) {
  const unsigned char first = static_cast<unsigned char>(text[at++]);
  if (first < 0x80) return first;
  int extra = 0;
  uint32_t code = 0;
  if (first >= 0xC2 && first <= 0xDF) {
    extra = 1;
    code = first & 0x1F;
  } else if (first >= 0xE0 && first <= 0xEF) {
    extra = 2;
    code = first & 0x0F;
  } else if (first >= 0xF0 && first <= 0xF4) {
    extra = 3;
    code = first & 0x07;
  } else {
    return 0xFFFD;
  }
  for (int i = 0; i < extra; ++i) {
    if (at >= text.size() || (static_cast<unsigned char>(text[at]) & 0xC0) != 0x80) {
      return 0xFFFD;
    }
    code = (code << 6) | (static_cast<unsigned char>(text[at++]) & 0x3F);
  }
  return code;
}

// Pasa a la codificación de las fuentes estándar del PDF (Windows-1252), que
// cubre el español entero y los símbolos habituales de un plano: ² ³ ° ± Ø × €.
std::string toAnsi(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (size_t at = 0; at < text.size();) {
    const uint32_t code = nextCodePoint(text, at);
    if (code == '\t') {
      out.push_back(' ');
    } else if (code < 0x20 || code == 0x7F) {
      continue;
    } else if (code < 0x7F || (code >= 0xA0 && code <= 0xFF)) {
      out.push_back(static_cast<char>(code));
    } else {
      switch (code) {
        case 0x20AC: out.push_back('\x80'); break;               // €
        case 0x2026: out.push_back('\x85'); break;               // …
        case 0x2018: out.push_back('\x91'); break;
        case 0x2019: out.push_back('\x92'); break;
        case 0x201C: out.push_back('\x93'); break;
        case 0x201D: out.push_back('\x94'); break;
        case 0x2022: out.push_back('\x95'); break;               // •
        case 0x2013: out.push_back('\x96'); break;
        case 0x2014: out.push_back('\x97'); break;
        case 0x2205: case 0x2300: out.push_back('\xD8'); break;  // Diámetro.
        // Espacios especiales: el separador de miles de algunos idiomas.
        case 0x2009: case 0x202F: out.push_back(' '); break;
        default: out.push_back('?'); break;
      }
    }
  }
  return out;
}

class Canvas {
 public:
  // `cell` es el grosor de línea: el tamaño de los puntos que deja `speck`.
  Canvas(const Bounds& view, double scale, double width, double height, double cell)
      : view_(view), scale_(scale), width_(width), height_(height), cell_(cell),
        columns_(static_cast<size_t>(width / cell) + 1),
        cells_(columns_ * (static_cast<size_t>(height / cell) + 1), false) {}

  std::string& stream() { return out_; }
  double scale() const { return scale_; }

  Vec2 toPage(Vec2 world) const {
    return {(world.x - view_.min.x) * scale_, (world.y - view_.min.y) * scale_};
  }

  void number(double value) {
    char buffer[24];
    const auto end =
        std::to_chars(buffer, buffer + sizeof(buffer), std::llround(value)).ptr;
    out_.append(buffer, static_cast<size_t>(end - buffer));
    out_.push_back(' ');
  }

  void decimal(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.4f ", value);
    // Según el idioma del teléfono, printf puede poner coma decimal.
    for (char* c = buffer; *c != '\0'; ++c) {
      if (*c == ',') *c = '.';
    }
    out_ += buffer;
  }

  void color(uint32_t argb, const char* op) {
    decimal(((argb >> 16) & 0xFF) / 255.0);
    decimal(((argb >> 8) & 0xFF) / 255.0);
    decimal((argb & 0xFF) / 255.0);
    out_ += op;
  }

  void stroke() {
    if (ops_ > 0) out_ += "S\n";
    ops_ = 0;
    penDown_ = false;
  }

  // --- Recorridos, en unidades de página -------------------------------------

  void moveTo(Vec2 to) {
    if (ops_ >= kMaxOpsPerStroke) stroke();
    current_ = to;
    penDown_ = false;
  }

  // Tramo recto, recortado al borde de la página. `last` fuerza a llegar al
  // punto exacto; los intermedios pueden saltarse si apenas avanzan.
  void lineTo(Vec2 to, bool last) {
    if (!last && penDown_ && std::abs(to.x - written_.x) < kDetail &&
        std::abs(to.y - written_.y) < kDetail) {
      return;
    }
    const Vec2 from = penDown_ ? written_ : current_;
    current_ = to;

    double t0 = 0.0;
    double t1 = 1.0;
    if (!clip(from, to, t0, t1)) {
      penDown_ = false;
      return;
    }
    const Vec2 delta = to - from;
    if (!penDown_ || t0 > 0.0) begin(from + delta * t0);
    point(from + delta * t1, "l\n");
    // Si se ha cortado por el borde, el siguiente tramo empieza de nuevo.
    if (t1 < 1.0) {
      penDown_ = false;
    } else {
      written_ = to;
    }
  }

  // Arco completo como curvas de Bézier, sin recortar: solo se usa cuando la
  // entidad cabe entera en la página.
  void arcTo(const Arc& arc, Vec2 to) {
    if (!penDown_) begin(current_);
    const int pieces =
        std::max(1, static_cast<int>(std::ceil(std::abs(arc.sweep) / (kPi / 2.0) - 1e-9)));
    const double step = arc.sweep / pieces;
    const double handle = 4.0 / 3.0 * std::tan(step / 4.0) * arc.radius;
    double angle = arc.startAngle;
    for (int i = 0; i < pieces; ++i) {
      const double next = angle + step;
      const Vec2 a{arc.center.x + arc.radius * std::cos(angle),
                   arc.center.y + arc.radius * std::sin(angle)};
      const Vec2 b{arc.center.x + arc.radius * std::cos(next),
                   arc.center.y + arc.radius * std::sin(next)};
      const Vec2 c1 = toPage({a.x - handle * std::sin(angle), a.y + handle * std::cos(angle)});
      const Vec2 c2 = toPage({b.x + handle * std::sin(next), b.y - handle * std::cos(next)});
      number(c1.x);
      number(c1.y);
      number(c2.x);
      number(c2.y);
      point(i + 1 == pieces ? to : toPage(b), "c\n");
      angle = next;
    }
    current_ = to;
    written_ = to;
  }

  // Un punto se pinta como un tramo de longitud cero con el extremo redondo.
  void dot(Vec2 at) {
    if (!inside(at)) return;
    moveTo(at);
    begin(at);
    point(at, "l\n");
  }

  // Algo demasiado pequeño para tener forma. No se puede omitir sin más: las
  // tramas de los sombreados son miles de motas así, y juntas son las que dan
  // el tono de la zona. Basta con un punto por celda y color.
  void speck(Vec2 at) {
    if (!inside(at)) return;
    const size_t cell = static_cast<size_t>(at.y / cell_) * columns_ +
                        static_cast<size_t>(at.x / cell_);
    if (cells_[cell]) return;
    cells_[cell] = true;
    usedCells_.push_back(cell);
    dot(at);
  }

  // Al cambiar de color se empieza de nuevo a contar motas.
  void resetSpecks() {
    for (const size_t cell : usedCells_) cells_[cell] = false;
    usedCells_.clear();
  }

  bool inside(Vec2 at) const {
    return at.x >= 0.0 && at.y >= 0.0 && at.x <= width_ && at.y <= height_;
  }

  // --- Texto -----------------------------------------------------------------

  // Escribe una línea con la base en `at`. El modo es el del PDF: 0 relleno, 1
  // solo contorno.
  void text(const std::string& ansi, Vec2 at, double height, double rotation, int mode) {
    if (ansi.empty()) return;
    const double c = std::cos(rotation);
    const double s = std::sin(rotation);
    out_ += "BT /F ";
    number(height);
    out_ += "Tf ";
    number(mode);
    out_ += "Tr ";
    decimal(c);
    decimal(s);
    decimal(-s);
    decimal(c);
    number(at.x);
    number(at.y);
    out_ += "Tm (";
    for (const char character : ansi) {
      if (character == '(' || character == ')' || character == '\\') out_.push_back('\\');
      out_.push_back(character);
    }
    out_ += ") Tj ET\n";
  }

  // Cierto si alguna parte de una línea de texto cae dentro de la página.
  bool textVisible(Vec2 at, double width, double height, double rotation) const {
    const Vec2 along{std::cos(rotation), std::sin(rotation)};
    const Vec2 up{-along.y, along.x};
    Bounds box;
    for (const double u : {0.0, width}) {
      for (const double v : {-0.25 * height, height}) box.expand(at + along * u + up * v);
    }
    return box.max.x >= 0.0 && box.max.y >= 0.0 && box.min.x <= width_ &&
           box.min.y <= height_;
  }

 private:
  void begin(Vec2 at) {
    point(at, "m\n");
    written_ = at;
    penDown_ = true;
  }

  void point(Vec2 at, const char* op) {
    number(at.x);
    number(at.y);
    out_ += op;
    ++ops_;
  }

  // Recorte de Liang-Barsky contra la página, con un margen para que no se vea
  // el remate de las líneas cortadas.
  bool clip(Vec2 from, Vec2 to, double& t0, double& t1) const {
    constexpr double kMargin = 2.0 * kUnitsPerPoint;
    const Vec2 delta = to - from;
    const double p[4] = {-delta.x, delta.x, -delta.y, delta.y};
    const double q[4] = {from.x + kMargin, width_ + kMargin - from.x, from.y + kMargin,
                         height_ + kMargin - from.y};
    for (int i = 0; i < 4; ++i) {
      if (p[i] == 0.0) {
        if (q[i] < 0.0) return false;
        continue;
      }
      const double t = q[i] / p[i];
      if (p[i] < 0.0) {
        t0 = std::max(t0, t);
      } else {
        t1 = std::min(t1, t);
      }
      if (t0 > t1) return false;
    }
    return true;
  }

  Bounds view_;
  double scale_;
  double width_;
  double height_;
  double cell_;
  size_t columns_;
  std::vector<bool> cells_;
  std::vector<size_t> usedCells_;
  std::string out_;
  Vec2 current_{};
  Vec2 written_{};
  bool penDown_ = false;
  int ops_ = 0;
};

void drawEntity(Canvas& canvas, const Entity& entity, const Bounds& view) {
  if (entity.vertices.empty()) return;
  if (entity.type == EntityType::Point) {
    canvas.dot(canvas.toPage(entity.vertices[0].position));
    return;
  }
  if (entity.vertices.size() < 2) return;

  const Bounds& box = entity.bounds;
  if (box.valid && std::max(box.max.x - box.min.x, box.max.y - box.min.y) *
                           canvas.scale() < kDetail) {
    canvas.speck(canvas.toPage(entity.vertices[0].position));
    return;
  }
  const bool whole = box.valid && box.min.x >= view.min.x && box.min.y >= view.min.y &&
                     box.max.x <= view.max.x && box.max.y <= view.max.y;

  const size_t count = entity.vertices.size();
  const size_t segments = entity.closed ? count : count - 1;
  canvas.moveTo(canvas.toPage(entity.vertices[0].position));
  for (size_t i = 0; i < segments; ++i) {
    const PolyVertex& from = entity.vertices[i];
    const Vec2 to = entity.vertices[(i + 1) % count].position;
    const bool last = i + 1 == segments;

    Arc arc;
    if (from.bulge == 0.0 || !arcFromBulge(from.position, to, from.bulge, arc) ||
        arc.radius * canvas.scale() < kDetail) {
      canvas.lineTo(canvas.toPage(to), last);
    } else if (whole) {
      canvas.arcTo(arc, canvas.toPage(to));
    } else {
      // Un arco que se sale puede tener un radio enorme: se trocea y cada tramo
      // se recorta como los demás.
      const std::vector<Vec2> path =
          tessellateArc(arc, to, kDetail / 2.0 / canvas.scale(), 4096);
      for (size_t k = 0; k < path.size(); ++k) {
        canvas.lineTo(canvas.toPage(path[k]), last && k + 1 == path.size());
      }
    }
  }
}

void drawText(Canvas& canvas, const Entity& entity) {
  if (entity.vertices.empty() || entity.text.empty()) return;
  const double height = entity.textHeight * canvas.scale();
  if (!(height >= kMinTextHeight * kUnitsPerPoint) ||
      height > kMaxTextHeight * kUnitsPerPoint) {
    return;
  }

  Vec2 at = canvas.toPage(entity.vertices[0].position);
  const Vec2 down{std::sin(entity.textRotation), -std::cos(entity.textRotation)};
  for (size_t start = 0; start <= entity.text.size();) {
    size_t end = entity.text.find('\n', start);
    if (end == std::string::npos) end = entity.text.size();
    const std::string line = toAnsi(entity.text.substr(start, end - start));
    if (!line.empty() &&
        canvas.textVisible(at, textWidth(line) * height, height, entity.textRotation)) {
      canvas.text(line, at, height, entity.textRotation, 0);
    }
    at = at + down * (height * kLineSpacing);
    start = end + 1;
  }
}

void drawMark(Canvas& canvas, const PdfMark& mark) {
  constexpr uint32_t kGreen = 0xFF27AE60u;
  constexpr uint32_t kWhite = 0xFFFFFFFFu;
  if (mark.points.empty()) return;

  std::string& out = canvas.stream();
  if (!mark.pointsOnly && mark.points.size() > 1) {
    canvas.color(kGreen, "RG ");
    canvas.number(1.0 * kUnitsPerPoint);
    out += "w\n";
    canvas.moveTo(canvas.toPage(mark.points[0]));
    const size_t count = mark.points.size();
    const size_t segments = mark.closed ? count : count - 1;
    for (size_t i = 0; i < segments; ++i) {
      canvas.lineTo(canvas.toPage(mark.points[(i + 1) % count]), i + 1 == segments);
    }
    canvas.stroke();
  }

  // Los puntos van con un cerco blanco para que destaquen entre las líneas.
  for (const auto& [ink, size] : {std::pair<uint32_t, double>{kWhite, 5.6}, {kGreen, 4.2}}) {
    canvas.color(ink, "RG ");
    canvas.number(size * kUnitsPerPoint);
    out += "w\n";
    for (const Vec2 point : mark.points) canvas.dot(canvas.toPage(point));
    canvas.stroke();
  }

  const Vec2 anchor = canvas.toPage(mark.points.back());
  const std::string label = toAnsi(mark.label);
  if (label.empty() || !canvas.inside(anchor)) return;

  const double height = 10.0 * kUnitsPerPoint;
  const Vec2 at{anchor.x - textWidth(label) * height / 2.0,
                anchor.y + 6.0 * kUnitsPerPoint};
  canvas.color(kWhite, "RG ");
  canvas.number(2.0 * kUnitsPerPoint);
  out += "w\n";
  canvas.text(label, at, height, 0.0, 1);
  canvas.color(kGreen, "rg\n");
  canvas.text(label, at, height, 0.0, 0);
}

bool deflate(const std::string& input, std::string& output) {
  uLongf size = compressBound(static_cast<uLong>(input.size()));
  output.resize(size);
  // Nivel 1: el más rápido. Los niveles altos tardan varias veces más para
  // quitar una parte pequeña del tamaño.
  const int result =
      compress2(reinterpret_cast<Bytef*>(&output[0]), &size,
                reinterpret_cast<const Bytef*>(input.data()),
                static_cast<uLong>(input.size()), Z_BEST_SPEED);
  if (result != Z_OK) return false;
  output.resize(size);
  return true;
}

// Texto de las propiedades del documento: UTF-16 en hexadecimal.
std::string infoString(const std::string& text) {
  std::string out = "<FEFF";
  char buffer[8];
  const auto unit = [&](uint32_t value) {
    std::snprintf(buffer, sizeof(buffer), "%04X", value);
    out += buffer;
  };
  for (size_t at = 0; at < text.size();) {
    const uint32_t code = nextCodePoint(text, at);
    if (code >= 0x10000) {
      unit(0xD800 + ((code - 0x10000) >> 10));
      unit(0xDC00 + ((code - 0x10000) & 0x3FF));
    } else {
      unit(code);
    }
  }
  return out + ">";
}

}  // namespace

uint32_t colorOnPaper(uint32_t color) {
  if (color < 0xFF000000u) return 0xFF000000u;  // Primer plano: negro.
  const double red = (color >> 16) & 0xFF;
  const double green = (color >> 8) & 0xFF;
  const double blue = color & 0xFF;
  constexpr double kMaxLuminance = 0.55;
  const double luminance = (0.299 * red + 0.587 * green + 0.114 * blue) / 255.0;
  if (luminance <= kMaxLuminance) return color;
  const double factor = kMaxLuminance / luminance;
  return 0xFF000000u | (static_cast<uint32_t>(red * factor) << 16) |
         (static_cast<uint32_t>(green * factor) << 8) |
         static_cast<uint32_t>(blue * factor);
}

std::string renderPdf(const Scene& scene, const PdfOptions& options) {
  const double worldWidth = options.view.max.x - options.view.min.x;
  const double worldHeight = options.view.max.y - options.view.min.y;
  if (!options.view.valid || !(worldWidth > 0.0) || !(worldHeight > 0.0) ||
      !std::isfinite(worldWidth) || !std::isfinite(worldHeight)) {
    return {};
  }

  const double pointsPerUnit = options.longSide / std::max(worldWidth, worldHeight);
  const double pageWidth = worldWidth * pointsPerUnit;
  const double pageHeight = worldHeight * pointsPerUnit;
  Canvas canvas(options.view, pointsPerUnit * kUnitsPerPoint, pageWidth * kUnitsPerPoint,
                pageHeight * kUnitsPerPoint,
                std::max(options.lineWidth, 0.1) * kUnitsPerPoint);

  std::vector<bool> hidden(0x10000, false);
  for (const uint16_t layer : options.hiddenLayers) hidden[layer] = true;

  // Agrupar por color evita repetirlo en cada línea.
  std::vector<uint32_t> visible;
  queryEntities(scene, options.view, visible);
  std::vector<std::pair<uint32_t, uint32_t>> order;
  order.reserve(visible.size());
  for (const uint32_t index : visible) {
    const Entity& entity = scene.entities[index];
    if (entity.type == EntityType::Text || hidden[entity.layerId]) continue;
    order.emplace_back(colorOnPaper(entity.color), index);
  }
  std::sort(order.begin(), order.end());

  std::string& out = canvas.stream();
  out.reserve(order.size() * 48 + 4096);
  out += "0.01 0 0 0.01 0 0 cm 1 J 1 j ";
  canvas.number(options.lineWidth * kUnitsPerPoint);
  out += "w\n";

  uint32_t lastColor = 0;
  for (const auto& [color, index] : order) {
    if (color != lastColor) {
      canvas.stroke();
      canvas.resetSpecks();
      canvas.color(color, "RG\n");
      lastColor = color;
    }
    drawEntity(canvas, scene.entities[index], options.view);
  }
  canvas.stroke();

  // Los textos se buscan en todo el plano: su caja es solo el punto donde
  // empiezan, y uno que arranca fuera de la vista puede entrar en ella.
  canvas.color(0xFF000000u, "rg\n");
  for (const Entity& entity : scene.entities) {
    if (entity.type != EntityType::Text || hidden[entity.layerId]) continue;
    drawText(canvas, entity);
  }

  for (const PdfMark& mark : options.marks) drawMark(canvas, mark);

  std::string content;
  if (!deflate(out, content)) return {};

  std::string pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
  pdf.reserve(content.size() + 2048);
  std::vector<size_t> offsets;
  const auto object = [&](const std::string& body) {
    offsets.push_back(pdf.size());
    pdf += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
  };

  // El tamaño de página solo necesita dos decimales; en enteros y separados a
  // mano para no depender del idioma del teléfono.
  const auto size = [](double points) {
    char buffer[32];
    const long long hundredths = std::llround(points * 100.0);
    std::snprintf(buffer, sizeof(buffer), "%lld.%02lld", hundredths / 100, hundredths % 100);
    return std::string(buffer);
  };

  object("<</Type/Catalog/Pages 2 0 R>>");
  object("<</Type/Pages/Kids[3 0 R]/Count 1>>");
  object("<</Type/Page/Parent 2 0 R/MediaBox[0 0 " + size(pageWidth) + " " +
         size(pageHeight) + "]/Contents 5 0 R/Resources<</Font<</F 4 0 R>>>>>>");
  object("<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>");
  object("<</Length " + std::to_string(content.size()) +
         "/Filter/FlateDecode>>\nstream\n" + content + "\nendstream");
  object("<</Title" + infoString(options.title) + "/Creator(Planos DWG)>>");

  const size_t xref = pdf.size();
  pdf += "xref\n0 " + std::to_string(offsets.size() + 1) + "\n0000000000 65535 f \n";
  for (const size_t offset : offsets) {
    char line[24];
    std::snprintf(line, sizeof(line), "%010zu 00000 n \n", offset);
    pdf += line;
  }
  pdf += "trailer\n<</Size " + std::to_string(offsets.size() + 1) +
         "/Root 1 0 R/Info 6 0 R>>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
  return pdf;
}

}  // namespace dwgcore
