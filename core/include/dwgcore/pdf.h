// Captura vectorial: la parte visible del plano, en un PDF de una página.
//
// El PDF se escribe directamente, sin pasar por el generador de Android, porque
// lo que se busca es que sea inmediato y que pese poco:
//   - solo entra lo que se ve, recortado al borde de la página;
//   - los arcos van como curvas de verdad, no troceados en segmentos;
//   - los textos usan Helvetica, que todo lector de PDF ya tiene, así que no hay
//     que incrustar ninguna fuente y además se pueden buscar y copiar.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "dwgcore/scene.h"

namespace dwgcore {

// Una medición que hay que dibujar encima del plano.
struct PdfMark {
  std::vector<Vec2> points;  // Coordenadas de mundo.
  bool closed = false;
  // Solo los puntos, sin unirlos: es como se marca un recuento.
  bool pointsOnly = false;
  std::string label;  // UTF-8. Va junto al último punto.
};

struct PdfOptions {
  Bounds view;  // Porción del plano que se captura, en coordenadas de mundo.
  std::vector<uint16_t> hiddenLayers;
  std::vector<PdfMark> marks;
  std::string title;  // UTF-8. Va en las propiedades del documento.

  // Lado largo de la página, en puntos. El corto sale de las proporciones de la
  // vista, para que la captura sea justo lo que se ve. 842 es el alto de un A4.
  double longSide = 842.0;
  double lineWidth = 0.3;  // Puntos: algo más de una décima de milímetro.
};

// Contenido completo del PDF, o vacío si la vista no es válida.
std::string renderPdf(const Scene& scene, const PdfOptions& options);

// Color con el que se imprime sobre papel blanco. Oscurece los que no se leerían
// —el amarillo, el cian— igual que hace la app con el fondo claro.
uint32_t colorOnPaper(uint32_t color);

}  // namespace dwgcore
