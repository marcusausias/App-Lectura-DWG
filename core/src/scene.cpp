#include "dwgcore/scene.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace dwgcore {

namespace {

// Nombre del símbolo al que pertenece una entidad.
//
// Se toma el bloque con nombre más interno de la ruta. Los bloques anónimos
// —los que empiezan por '*', que AutoCAD genera para agrupaciones y cotas— se
// saltan: contar "*U" no le dice nada a nadie, mientras que contar
// "Valve Group 2" sí.
std::string symbolNameOf(const Entity& entity) {
  for (auto it = entity.blockPath.rbegin(); it != entity.blockPath.rend(); ++it) {
    if (it->empty()) continue;
    // Los bloques de una referencia externa llevan delante el nombre de esta:
    // "BASE|*D#1F" sigue siendo un bloque anónimo.
    const size_t bar = it->rfind('|');
    const size_t start = bar == std::string::npos ? 0 : bar + 1;
    if (start < it->size() && (*it)[start] != '*') return *it;
  }
  return {};
}

// Un grupo se considera perdido si no pasa de esta parte del total...
constexpr double kStrayMaxShare = 0.05;
// ...y si el vacío que lo separa es al menos estas veces el tamaño del resto.
constexpr double kStrayMinGap = 5.0;
// Tope de grupos que se descartan. En la práctica bastan uno o dos.
constexpr int kStrayMaxRounds = 32;

double extentOf(const Bounds& box) {
  return std::max(box.max.x - box.min.x, box.max.y - box.min.y);
}

}  // namespace

Bounds mainBoundsOf(const std::vector<Bounds>& boxes, uint32_t* strayCount) {
  if (strayCount != nullptr) *strayCount = 0;

  // Índices ordenados por el borde inferior en cada eje. Se ordenan una sola
  // vez; en cada ronda solo se quitan los descartados.
  std::vector<uint32_t> order[2];
  for (uint32_t i = 0; i < boxes.size(); ++i) {
    if (boxes[i].valid) order[0].push_back(i);
  }
  const size_t total = order[0].size();
  order[1] = order[0];

  const auto low = [&](uint32_t i, int axis) {
    return axis == 0 ? boxes[i].min.x : boxes[i].min.y;
  };
  const auto high = [&](const Bounds& box, int axis) {
    return axis == 0 ? box.max.x : box.max.y;
  };
  for (int axis = 0; axis < 2; ++axis) {
    std::sort(order[axis].begin(), order[axis].end(),
              [&](uint32_t a, uint32_t b) { return low(a, axis) < low(b, axis); });
  }

  const size_t allowed = static_cast<size_t>(static_cast<double>(total) * kStrayMaxShare);
  std::vector<bool> dropped(boxes.size(), false);
  size_t droppedCount = 0;

  for (int round = 0; round < kStrayMaxRounds && droppedCount < allowed; ++round) {
    bool found = false;
    for (int axis = 0; axis < 2 && !found; ++axis) {
      const std::vector<uint32_t>& sorted = order[axis];
      const size_t count = sorted.size();
      if (count < 2) break;

      // Extensión de lo que queda a cada lado de cada posible corte.
      std::vector<Bounds> before(count);
      std::vector<Bounds> after(count);
      for (size_t i = 0; i < count; ++i) {
        if (i > 0) before[i] = before[i - 1];
        before[i].merge(boxes[sorted[i]]);
        const size_t j = count - 1 - i;
        if (i > 0) after[j] = after[j + 1];
        after[j].merge(boxes[sorted[j]]);
      }

      for (size_t cut = 1; cut < count && !found; ++cut) {
        const double gap = low(sorted[cut], axis) - high(before[cut - 1], axis);
        if (gap <= 0.0) continue;

        const bool dropBefore = cut <= count - cut;
        const size_t minority = dropBefore ? cut : count - cut;
        if (droppedCount + minority > allowed) continue;

        const double extent = extentOf(dropBefore ? after[cut] : before[cut - 1]);
        if (!(extent > 0.0) || gap < extent * kStrayMinGap) continue;

        const size_t first = dropBefore ? 0 : cut;
        for (size_t i = first; i < first + minority; ++i) dropped[sorted[i]] = true;
        droppedCount += minority;
        found = true;
      }
    }
    if (!found) break;

    for (std::vector<uint32_t>& sorted : order) {
      sorted.erase(std::remove_if(sorted.begin(), sorted.end(),
                                  [&](uint32_t i) { return dropped[i]; }),
                   sorted.end());
    }
  }

  Bounds result;
  for (uint32_t i : order[0]) result.merge(boxes[i]);
  if (strayCount != nullptr) *strayCount = static_cast<uint32_t>(droppedCount);
  return result;
}

Scene buildScene(std::vector<Entity> entities, int nodeCapacity,
                 const LayerTable* layerTable) {
  Scene scene;
  scene.entities = std::move(entities);

  // El índice 0 queda reservado para la geometría suelta del espacio modelo.
  scene.blocks.push_back(BlockInfo{});

  std::unordered_map<std::string, uint16_t> blockByName;
  // Instancias ya contadas, para no sumar una puerta tantas veces como líneas
  // tenga dibujadas.
  std::unordered_set<uint64_t> countedInstances;

  std::unordered_map<std::string, uint16_t> byName;
  std::vector<Bounds> boxes;
  boxes.reserve(scene.entities.size());

  for (Entity& entity : scene.entities) {
    auto found = byName.find(entity.layer);
    if (found == byName.end()) {
      // El índice se guarda en 16 bits. Un plano con más de 65.000 capas no
      // existe; si apareciera, todo lo que sobra cae en la capa 0 en vez de
      // desbordar en silencio.
      if (scene.layers.size() < 0xFFFF) {
        const uint16_t id = static_cast<uint16_t>(scene.layers.size());
        scene.layers.push_back(entity.layer);
        LayerStyle style;
        if (layerTable != nullptr) {
          const auto known = layerTable->find(entity.layer);
          if (known != layerTable->end()) style = known->second;
        }
        scene.layerStyles.push_back(style);
        found = byName.emplace(entity.layer, id).first;
      } else {
        entity.layerId = 0;
        entity.layer.clear();
        if (entity.color == kColorByLayer || entity.color == kColorByBlock) {
          entity.color = kColorForeground;
        }
        boxes.push_back(entity.bounds);
        scene.bounds.merge(entity.bounds);
        continue;
      }
    }
    entity.layerId = found->second;
    entity.layer.clear();
    if (entity.color == kColorByLayer) {
      entity.color = scene.layerStyles[entity.layerId].color;
    } else if (entity.color == kColorByBlock) {
      entity.color = kColorForeground;
    }

    const std::string symbol = symbolNameOf(entity);
    if (!symbol.empty()) {
      auto block = blockByName.find(symbol);
      if (block == blockByName.end() && scene.blocks.size() < 0xFFFF) {
        const uint16_t id = static_cast<uint16_t>(scene.blocks.size());
        scene.blocks.push_back(BlockInfo{symbol, 0});
        block = blockByName.emplace(symbol, id).first;
      }
      if (block != blockByName.end()) {
        entity.blockId = block->second;
        // Una instancia se cuenta una sola vez, aunque aporte cien líneas.
        const uint64_t key =
            (static_cast<uint64_t>(entity.blockId) << 32) | entity.instanceId;
        if (countedInstances.insert(key).second) {
          scene.blocks[entity.blockId].instanceCount += 1;
        }
      }
    }
    entity.blockPath.clear();
    entity.blockPath.shrink_to_fit();

    boxes.push_back(entity.bounds);
    scene.bounds.merge(entity.bounds);
  }

  scene.mainBounds = mainBoundsOf(boxes, &scene.strayCount);
  scene.index.build(boxes, nodeCapacity);
  return scene;
}

void queryEntities(const Scene& scene, const Bounds& area,
                   std::vector<uint32_t>& results) {
  scene.index.query(area, results);

  size_t kept = 0;
  for (size_t i = 0; i < results.size(); ++i) {
    const Bounds& box = scene.entities[results[i]].bounds;
    if (!box.valid) continue;
    const bool overlaps = !(area.min.x > box.max.x || area.max.x < box.min.x ||
                            area.min.y > box.max.y || area.max.y < box.min.y);
    if (overlaps) results[kept++] = results[i];
  }
  results.resize(kept);
}

}  // namespace dwgcore
