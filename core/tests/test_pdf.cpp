// Tests de la captura vectorial en PDF.

#include <zlib.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "dwgcore/pdf.h"
#include "dwgcore/scene.h"

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const std::string& what) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FALLO: %s\n", what.c_str());
  }
}

using namespace dwgcore;

Bounds box(double x0, double y0, double x1, double y1) {
  Bounds bounds;
  bounds.expand(Vec2{x0, y0});
  bounds.expand(Vec2{x1, y1});
  return bounds;
}

PdfOptions viewOf(double x0, double y0, double x1, double y1) {
  PdfOptions options;
  options.view = box(x0, y0, x1, y1);
  return options;
}

Entity textAt(Vec2 at, double height, const std::string& content) {
  Entity entity;
  entity.type = EntityType::Text;
  entity.vertices = {{at, 0.0}};
  entity.text = content;
  entity.textHeight = height;
  updateBounds(entity);
  return entity;
}

// Instrucciones de dibujo de la página, ya descomprimidas.
std::string contentOf(const std::string& pdf) {
  const size_t start = pdf.find("stream\n") + 7;
  const size_t length = std::strtoul(pdf.c_str() + pdf.find("/Length ") + 8, nullptr, 10);
  std::string out(1 << 22, '\0');
  uLongf size = static_cast<uLongf>(out.size());
  if (uncompress(reinterpret_cast<Bytef*>(&out[0]), &size,
                 reinterpret_cast<const Bytef*>(pdf.data() + start),
                 static_cast<uLong>(length)) != Z_OK) {
    return {};
  }
  out.resize(size);
  return out;
}

// Cuenta las líneas que terminan en un operador.
int countOps(const std::string& content, const std::string& op) {
  std::istringstream lines(content);
  std::string line;
  int count = 0;
  while (std::getline(lines, line)) {
    if (line.size() >= op.size() && line.compare(line.size() - op.size(), op.size(), op) == 0) {
      ++count;
    }
  }
  return count;
}

// Coordenadas de todos los movimientos y tramos rectos.
std::vector<Vec2> pointsOf(const std::string& content) {
  std::istringstream lines(content);
  std::string line;
  std::vector<Vec2> points;
  while (std::getline(lines, line)) {
    double x = 0.0;
    double y = 0.0;
    char op = 0;
    if (std::sscanf(line.c_str(), "%lf %lf %c", &x, &y, &op) == 3 && (op == 'm' || op == 'l')) {
      points.push_back({x, y});
    }
  }
  return points;
}

void testStructure() {
  std::printf("pdf: el archivo está bien formado\n");
  const Scene scene = buildScene({makeLine({0, 0}, {100, 50})});
  const std::string pdf = renderPdf(scene, viewOf(0, 0, 100, 50));

  check(pdf.compare(0, 8, "%PDF-1.4") == 0, "cabecera");
  check(pdf.find("%%EOF") != std::string::npos, "final");
  check(pdf.find("/MediaBox[0 0 842.00 421.00]") != std::string::npos,
        "la página tiene las proporciones de la vista");

  // Cada entrada de la tabla tiene que apuntar justo al objeto que dice.
  const size_t xref = std::strtoul(pdf.c_str() + pdf.rfind("startxref\n") + 10, nullptr, 10);
  check(pdf.compare(xref, 5, "xref\n") == 0, "startxref apunta a la tabla");
  const size_t table = pdf.find("0000000000 65535 f \n", xref) + 20;
  for (int i = 1; i <= 6; ++i) {
    const size_t at = std::strtoul(pdf.c_str() + table + (i - 1) * 20, nullptr, 10);
    const std::string expected = std::to_string(i) + " 0 obj\n";
    check(pdf.compare(at, expected.size(), expected) == 0, "objeto " + std::to_string(i));
  }
  check(!contentOf(pdf).empty(), "el contenido se descomprime");
}

void testOnlyVisibleIsExported() {
  std::printf("pdf: solo entra lo visible, recortado al borde\n");
  Entity hidden = makeLine({10, 10}, {20, 20});
  hidden.layer = "OCULTA";
  Entity shown = makeLine({-1000, 50}, {1000, 50});
  shown.layer = "VISIBLE";
  Entity outside = makeLine({500, 500}, {600, 600});
  outside.layer = "VISIBLE";
  // Su caja toca la vista, pero la línea pasa de largo por la esquina.
  Entity corner = makeLine({90, 200}, {200, 90});
  corner.layer = "VISIBLE";

  const Scene scene = buildScene({hidden, shown, outside, corner});
  PdfOptions options = viewOf(0, 0, 100, 100);
  options.hiddenLayers = {scene.entities[0].layerId};
  const std::vector<Vec2> points = pointsOf(contentOf(renderPdf(scene, options)));

  check(points.size() == 2, "una sola línea");
  for (const Vec2 point : points) {
    check(point.x >= -201 && point.x <= 84401, "recortada al ancho de la página");
    check(std::fabs(point.y - 42100) <= 1, "a su altura");
  }
}

void testArcsStayCurves() {
  std::printf("pdf: los arcos completos son curvas y pasan por donde deben\n");
  const Scene circle = buildScene({makeCircle({50, 50}, 20)});
  const std::string whole = contentOf(renderPdf(circle, viewOf(0, 0, 100, 100)));
  check(countOps(whole, " c") == 4, "un círculo son cuatro curvas");
  check(countOps(whole, " l") == 0, "y ningún segmento");

  // Arco horario (bulge negativo): el punto medio del recorrido tiene que caer
  // al lado correcto de la cuerda.
  const Scene clockwise = buildScene({makePolyline({{{20, 50}, -1.0}, {{80, 50}, 0.0}}, false)});
  const std::string arc = contentOf(renderPdf(clockwise, viewOf(0, 0, 100, 100)));
  double c[6] = {0};
  std::istringstream lines(arc);
  std::string line;
  bool found = false;
  while (!found && std::getline(lines, line)) {
    found = line.size() > 2 && line.compare(line.size() - 2, 2, " c") == 0 &&
            std::sscanf(line.c_str(), "%lf %lf %lf %lf %lf %lf", &c[0], &c[1], &c[2], &c[3],
                        &c[4], &c[5]) == 6;
  }
  check(found, "hay curva");
  check(std::fabs(c[4] - 42100) <= 1 && std::fabs(c[5] - 0.8 * 84200) <= 1,
        "un bulge negativo pasa por arriba");

  // Al acercarse, el círculo se sale: se recorta sin perder la forma.
  const std::string partial = contentOf(renderPdf(circle, viewOf(60, 40, 80, 60)));
  check(countOps(partial, " c") == 0, "uno cortado va en segmentos");
  bool onCircle = true;
  for (const Vec2 point : pointsOf(partial)) {
    const double x = 60 + point.x / 84200 * 20 - 50;
    const double y = 40 + point.y / 84200 * 20 - 50;
    onCircle = onCircle && std::fabs(std::sqrt(x * x + y * y) - 20) < 0.002;
  }
  check(onCircle, "todos sus puntos están en el círculo");
}

void testTinyDetailIsDropped() {
  std::printf("pdf: el detalle invisible no engorda el archivo\n");
  std::vector<PolyVertex> dense;
  for (int i = 0; i <= 10000; ++i) dense.push_back({{i * 0.01, 50}, 0.0});
  const Scene scene = buildScene({makePolyline(dense, false)});
  const std::vector<Vec2> points =
      pointsOf(contentOf(renderPdf(scene, viewOf(-1e4, -1e4, 1e4, 1e4))));
  check(points.size() < 100, "una línea muy troceada se simplifica");
  check(!points.empty() && std::fabs(points.back().x - (1e4 + 100) / 2e4 * 84200) <= 1,
        "pero llega exactamente a su final");
}

void testHatchKeepsItsTone() {
  std::printf("pdf: una trama de motas diminutas conserva el tono sin repetirse\n");
  std::vector<Entity> dots;
  for (int y = 0; y < 100; ++y) {
    for (int x = 0; x < 100; ++x) {
      dots.push_back(makeLine({x * 0.01, y * 0.01}, {x * 0.01 + 0.002, y * 0.01}));
    }
  }
  const Scene scene = buildScene(dots);
  const int marks =
      countOps(contentOf(renderPdf(scene, viewOf(-500, -500, 500, 500))), " m");
  // La trama ocupa 0,84 puntos de lado: unas pocas celdas de 0,3.
  check(marks >= 9 && marks <= 25, "un punto por celda, no diez mil");
}

void testTexts() {
  std::printf("pdf: textos con acentos, símbolos y varias líneas\n");
  const Scene scene = buildScene({
      textAt({10, 50}, 5, "Salón (12 m²)\nØ20"),
      textAt({-20, 80}, 5, "EMPIEZA FUERA DE LA VISTA"),
      textAt({-500, 20}, 5, "LEJOS"),
      textAt({10, 20}, 0.001, "ILEGIBLE"),
  });
  const std::string content = contentOf(renderPdf(scene, viewOf(0, 0, 100, 100)));
  check(content.find("(Sal\xF3n \\(12 m\xB2\\)) Tj") != std::string::npos,
        "acentos y paréntesis");
  check(content.find("(\xD8" "20) Tj") != std::string::npos, "la segunda línea aparte");
  check(content.find("(EMPIEZA") != std::string::npos,
        "un texto que empieza fuera pero se ve, entra");
  check(content.find("LEJOS") == std::string::npos, "uno que no llega a verse, no");
  check(content.find("ILEGIBLE") == std::string::npos, "uno ilegible, tampoco");
}

void testMarks() {
  std::printf("pdf: las mediciones van encima\n");
  const Scene scene = buildScene({makeLine({0, 0}, {100, 100})});
  PdfOptions options = viewOf(0, 0, 100, 100);
  PdfMark area;
  area.points = {{10, 10}, {50, 10}, {50, 50}};
  area.closed = true;
  area.label = "800,000 m²";
  PdfMark far;
  far.points = {{900, 900}};
  far.pointsOnly = true;
  far.label = "FUERA";
  options.marks = {area, far};
  options.title = "Plano Ñ";
  const std::string pdf = renderPdf(scene, options);
  const std::string content = contentOf(pdf);
  check(content.find("(800,000 m\xB2) Tj") != std::string::npos, "con su etiqueta");
  check(content.find("FUERA") == std::string::npos, "las de fuera de la vista no");
  check(pdf.find("<FEFF0050006C0061006E006F002000D1>") != std::string::npos,
        "el título admite cualquier letra");
}

void testColors() {
  std::printf("pdf: los colores se leen sobre papel\n");
  check(colorOnPaper(kColorForeground) == 0xFF000000u, "el primer plano es negro");
  check(colorOnPaper(0xFFFF0000u) == 0xFFFF0000u, "el rojo se queda como está");
  const uint32_t yellow = colorOnPaper(0xFFFFFF00u);
  check(((yellow >> 16) & 0xFF) < 200 && (yellow & 0xFF) == 0, "el amarillo se oscurece");
}

void testInvalidView() {
  std::printf("pdf: una vista sin tamaño no produce archivo\n");
  const Scene scene = buildScene({makeLine({0, 0}, {1, 1})});
  check(renderPdf(scene, viewOf(5, 5, 5, 9)).empty(), "ancho cero");
  check(renderPdf(scene, PdfOptions{}).empty(), "vista sin definir");
  check(!renderPdf(scene, viewOf(50, 50, 60, 60)).empty(), "una zona vacía sí: página en blanco");
}

}  // namespace

int main() {
  testStructure();
  testOnlyVisibleIsExported();
  testArcsStayCurves();
  testTinyDetailIsDropped();
  testHatchKeepsItsTone();
  testTexts();
  testMarks();
  testColors();
  testInvalidView();

  std::printf("\n%d comprobaciones, %d fallos\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
