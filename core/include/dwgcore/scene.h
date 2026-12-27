// Escena: el plano ya listo para dibujar y medir.
//
// Es lo que se guarda en caché. A partir de aquí no se vuelve a tocar el DWG:
// abrir un plano por segunda vez consiste en leer este bloque y poco más.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "dwgcore/entity.h"
#include "dwgcore/spatial.h"

namespace dwgcore {

// Símbolo del dibujo (un bloque de AutoCAD) y cuántas veces está colocado.
//
// El recuento es lo que responde a "¿cuántas puertas como esta hay?" sin
// recorrer el plano entero cada vez que se pregunta.
struct BlockInfo {
  std::string name;
  int instanceCount = 0;
};

// Cómo viene una capa en el DWG: su color y si estaba apagada o congelada.
struct LayerStyle {
  uint32_t color = kColorForeground;  // 0xFFRRGGBB o kColorForeground.
  bool hidden = false;
};

using LayerTable = std::map<std::string, LayerStyle>;

struct Scene {
  // Nombres de capa sin repetir. Las entidades apuntan aquí por índice, que es
  // también como se agrupan los lotes de dibujo y como funciona el panel de
  // capas: encender o apagar una es marcar un índice.
  std::vector<std::string> layers;

  // En paralelo con `layers`. Una capa que el proyectista dejó apagada o
  // congelada arranca oculta: lo normal es que contenga líneas auxiliares que
  // no deben verse ni medirse, y enseñarlas hace que el plano no se parezca al
  // de AutoCAD.
  std::vector<LayerStyle> layerStyles;

  // Símbolos, sin repetir. Las entidades apuntan aquí con `blockId`; el índice
  // 0 está reservado para lo que no viene de ningún bloque.
  std::vector<BlockInfo> blocks;

  std::vector<Entity> entities;

  // Extensión de todo lo que hay en el archivo, incluido lo que se quedó
  // perdido lejos del dibujo.
  Bounds bounds;

  // Extensión del dibujo propiamente dicho, sin los objetos perdidos. Es la que
  // sirve para encuadrar y para elegir el origen de los vértices: un solo punto
  // olvidado en el (0,0) de un plano en coordenadas UTM deja `bounds` midiendo
  // miles de kilómetros y el edificio reducido a un par de píxeles.
  Bounds mainBounds;
  // Cuántas entidades quedan fuera de `mainBounds` por estar perdidas.
  uint32_t strayCount = 0;

  SpatialIndex index;
};

// Entidades que realmente cortan el área.
//
// `Scene::index` hace un descarte grueso: devuelve hojas enteras del árbol, así
// que incluye vecinos que no llegan a tocar el área. Para dibujar da igual
// —dibujar de más no se nota—, pero al buscar puntos de enganche o al decidir
// qué se ha tocado hay que afinar, y eso se hace aquí contrastando la caja de
// cada candidato.
void queryEntities(const Scene& scene, const Bounds& area,
                   std::vector<uint32_t>& results);

// Extensión del grueso del dibujo.
//
// Descarta un grupo de entidades solo si se cumplen las dos cosas: son una
// parte mínima del plano y las separa del resto un vacío varias veces mayor que
// el propio dibujo. Con eso caen los restos olvidados a kilómetros, pero no un
// alzado, un cajetín o un detalle colocados a un lado.
//
// `strayCount`, si se pasa, recibe cuántas entidades se han dejado fuera.
Bounds mainBoundsOf(const std::vector<Bounds>& boxes, uint32_t* strayCount = nullptr);

// Monta la escena a partir de las entidades ya aplanadas: unifica los nombres
// de capa, calcula la extensión total y construye el índice espacial.
//
// `layerTable` es la tabla de capas del DWG. Con ella se resuelven los colores
// "por capa" y se sabe qué capas arrancan ocultas; sin ella todo sale en el
// color de primer plano.
Scene buildScene(std::vector<Entity> entities, int nodeCapacity = 16,
                 const LayerTable* layerTable = nullptr);

}  // namespace dwgcore
