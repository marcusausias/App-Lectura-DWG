#include "dwgcore/snap.h"

#include <algorithm>
#include <cmath>

namespace dwgcore {
namespace {

struct Segment {
  Vec2 from;
  Vec2 to;
  uint32_t entity = kNoEntity;
  // Un arco se trocea para poder cruzarlo con otras líneas, pero sus puntos
  // intermedios no existen en el plano: solo los extremos de verdad enganchan.
  bool fromIsVertex = true;
  bool toIsVertex = true;
  // Arco del que procede, si es curvo. Sirve para dar el punto exacto.
  bool curved = false;
  Arc arc;
  // Del punto consultado al tramo.
  double distance = 0.0;
};

// Punto medio de un tramo curvo del plano.
struct ArcMiddle {
  Vec2 point;
  uint32_t entity = kNoEntity;
};

// Prioridad entre tipos de enganche. Cuanto menor, antes se elige.
//
// Coincide con la que usa AutoCAD y con lo que espera quien mide: si hay una
// esquina cerca, se quiere la esquina, no un punto cualquiera de la línea que
// pase por ahí. El punto sobre la línea es el último recurso.
int priorityOf(SnapType type) {
  switch (type) {
    case SnapType::Endpoint: return 0;
    case SnapType::Intersection: return 1;
    case SnapType::Midpoint: return 2;
    case SnapType::Perpendicular: return 3;
    case SnapType::OnEdge: return 4;
    default: return 100;
  }
}

bool isHidden(const std::vector<uint16_t>& hidden, uint16_t layerId) {
  return std::find(hidden.begin(), hidden.end(), layerId) != hidden.end();
}

// Punto del segmento más cercano a `point`, y su parámetro sobre el segmento.
Vec2 closestOnSegment(Vec2 from, Vec2 to, Vec2 point, double& outT) {
  const Vec2 direction = to - from;
  const double lengthSquared = dot(direction, direction);
  if (lengthSquared <= 0.0) {
    outT = 0.0;
    return from;
  }
  double t = dot(point - from, direction) / lengthSquared;
  t = std::clamp(t, 0.0, 1.0);
  outT = t;
  return from + direction * t;
}

// Cruce entre dos segmentos. Solo cuenta si cae dentro de ambos: prolongarlos
// daría enganches a cruces que en el plano no existen.
bool segmentIntersection(Vec2 a1, Vec2 a2, Vec2 b1, Vec2 b2, Vec2& out) {
  const Vec2 da = a2 - a1;
  const Vec2 db = b2 - b1;
  const double denominator = cross(da, db);
  // Paralelos o degenerados: no hay un punto de cruce único.
  if (std::abs(denominator) < 1e-12) return false;

  const Vec2 delta = b1 - a1;
  const double t = cross(delta, db) / denominator;
  const double u = cross(delta, da) / denominator;
  if (t < 0.0 || t > 1.0 || u < 0.0 || u > 1.0) return false;

  out = a1 + da * t;
  return true;
}

bool overlapsArea(const Bounds& box, Vec2 center, double radius) {
  if (!box.valid) return false;
  return !(center.x + radius < box.min.x || center.x - radius > box.max.x ||
           center.y + radius < box.min.y || center.y - radius > box.max.y);
}

// Reúne todos los tramos que pasan por el área, sin tope: en una zona densa
// caben miles bajo el dedo, y cortar la lista dejaría fuera justo el tocado.
std::vector<Segment> collectSegments(const Scene& scene, Vec2 query,
                                     const SnapOptions& options,
                                     const std::vector<uint16_t>& hiddenLayers,
                                     std::vector<ArcMiddle>& arcMiddles) {
  std::vector<Segment> segments;

  Bounds area;
  area.expand(Vec2{query.x - options.radius, query.y - options.radius});
  area.expand(Vec2{query.x + options.radius, query.y + options.radius});

  std::vector<uint32_t> candidates;
  queryEntities(scene, area, candidates);

  // El teselado se afina con el radio de búsqueda, no con el tamaño del plano:
  // lo que importa aquí es la precisión a la escala a la que se está mirando.
  const double sagitta = std::max(options.radius / 64.0, 1e-12);

  auto add = [&](Segment segment) {
    // Una polilínea larga puede cruzar el área con un solo tramo útil; el resto
    // se descarta antes de hacer ninguna cuenta.
    Bounds box;
    box.expand(segment.from);
    box.expand(segment.to);
    if (!overlapsArea(box, query, options.radius)) return;

    double t = 0.0;
    segment.distance =
        distance(query, closestOnSegment(segment.from, segment.to, query, t));
    if (segment.distance <= options.radius) segments.push_back(segment);
  };

  for (uint32_t index : candidates) {
    const Entity& entity = scene.entities[index];
    if (entity.type == EntityType::Text) continue;
    if (entity.vertices.size() < 2) continue;
    if (isHidden(hiddenLayers, entity.layerId)) continue;

    const size_t count = entity.vertices.size();
    const size_t spans = entity.closed ? count : count - 1;
    for (size_t i = 0; i < spans; ++i) {
      const PolyVertex& start = entity.vertices[i];
      const Vec2 end = entity.vertices[(i + 1) % count].position;

      Segment segment;
      segment.entity = index;
      segment.from = start.position;
      if (!arcFromBulge(start.position, end, start.bulge, segment.arc)) {
        segment.to = end;
        add(segment);
        continue;
      }

      segment.curved = true;
      const Arc& arc = segment.arc;
      // El círculo completo del arco no toca el área: no hace falta trocearlo.
      const double toCenter = distance(query, arc.center);
      if (std::abs(toCenter - arc.radius) > options.radius) continue;
      const double middle = arc.startAngle + arc.sweep * 0.5;
      arcMiddles.push_back({{arc.center.x + arc.radius * std::cos(middle),
                             arc.center.y + arc.radius * std::sin(middle)},
                            index});

      const std::vector<Vec2> path = tessellateArc(arc, end, sagitta);
      for (size_t k = 0; k < path.size(); ++k) {
        segment.to = path[k];
        segment.fromIsVertex = k == 0;
        segment.toIsVertex = k + 1 == path.size();
        add(segment);
        segment.from = segment.to;
      }
    }
  }

  return segments;
}

// Punto del tramo más cercano a `query`. En los curvos se calcula sobre el arco
// y no sobre la cuerda, para que el resultado esté en la curva y no cerca.
Vec2 nearestOn(const Segment& segment, Vec2 query) {
  double t = 0.0;
  const Vec2 nearest = closestOnSegment(segment.from, segment.to, query, t);
  if (!segment.curved) return nearest;

  const Vec2 center = segment.arc.center;
  const Vec2 out = query - center;
  const double length = std::sqrt(dot(out, out));
  if (length <= 0.0) return nearest;

  // Vale si la dirección del punto cae dentro de este trozo del arco; si no, lo
  // más cercano es uno de sus dos extremos, que ya están en la curva.
  const double turn = segment.arc.sweep < 0.0 ? -1.0 : 1.0;
  if (cross(segment.from - center, out) * turn < 0.0 ||
      cross(out, segment.to - center) * turn < 0.0) {
    return distance(query, segment.from) < distance(query, segment.to) ? segment.from
                                                                       : segment.to;
  }
  return center + out * (segment.arc.radius / length);
}

}  // namespace

SnapResult snap(const Scene& scene, Vec2 query, const SnapOptions& options,
                const std::vector<uint16_t>& hiddenLayers) {
  SnapResult best;
  int bestPriority = 1000;

  std::vector<ArcMiddle> arcMiddles;
  const std::vector<Segment> segments =
      collectSegments(scene, query, options, hiddenLayers, arcMiddles);

  auto consider = [&](SnapType type, Vec2 point, uint32_t entity) {
    const double distance = dwgcore::distance(query, point);
    if (distance > options.radius) return;

    const int priority = priorityOf(type);
    // Entre dos enganches del mismo tipo gana el más cercano; entre tipos
    // distintos, el de más prioridad aunque quede algo más lejos.
    if (priority > bestPriority) return;
    if (priority == bestPriority && best.found() && distance >= best.distance) return;

    best.type = type;
    best.point = point;
    best.entityIndex = entity;
    best.distance = distance;
    bestPriority = priority;
  };

  for (const Segment& segment : segments) {
    if (options.endpoint) {
      if (segment.fromIsVertex) consider(SnapType::Endpoint, segment.from, segment.entity);
      if (segment.toIsVertex) consider(SnapType::Endpoint, segment.to, segment.entity);
    }
    if (options.midpoint && !segment.curved) {
      consider(SnapType::Midpoint, (segment.from + segment.to) * 0.5, segment.entity);
    }

    if (options.onEdge) {
      consider(SnapType::OnEdge, nearestOn(segment, query), segment.entity);
    }

    if (options.perpendicular && options.hasReference) {
      double footT = 0.0;
      const Vec2 foot =
          closestOnSegment(segment.from, segment.to, options.reference, footT);
      // Solo vale si el pie cae dentro del tramo: fuera de él la perpendicular
      // no toca la línea que se ve dibujada.
      if (footT > 0.0 && footT < 1.0) {
        consider(SnapType::Perpendicular, foot, segment.entity);
      }
    }
  }

  if (options.midpoint) {
    for (const ArcMiddle& middle : arcMiddles) {
      consider(SnapType::Midpoint, middle.point, middle.entity);
    }
  }

  if (options.intersection) {
    // Un cruce no puede estar más cerca que ninguno de sus dos tramos, así que
    // basta con probar los más próximos.
    std::vector<uint32_t> order(segments.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<uint32_t>(i);
    const size_t nearby =
        std::min(order.size(), static_cast<size_t>(options.maxCrossingSegments));
    std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(nearby),
                      order.end(), [&](uint32_t a, uint32_t b) {
                        if (segments[a].distance != segments[b].distance) {
                          return segments[a].distance < segments[b].distance;
                        }
                        return a < b;
                      });
    for (size_t m = 0; m < nearby; ++m) {
      const size_t i = order[m];
      for (size_t n = m + 1; n < nearby; ++n) {
        const size_t j = order[n];
        // Dos tramos de la misma polilínea comparten vértice por definición:
        // ese cruce ya lo cubre el enganche a extremo.
        if (segments[i].entity == segments[j].entity) continue;

        Vec2 point;
        if (segmentIntersection(segments[i].from, segments[i].to, segments[j].from,
                                segments[j].to, point)) {
          consider(SnapType::Intersection, point, segments[i].entity);
        }
      }
    }
  }

  return best;
}

uint32_t pickEntity(const Scene& scene, Vec2 query, double radius,
                    const std::vector<uint16_t>& hiddenLayers) {
  SnapOptions options;
  options.radius = radius;
  options.endpoint = false;
  options.midpoint = false;
  options.intersection = false;
  options.perpendicular = false;
  options.onEdge = true;

  const SnapResult result = snap(scene, query, options, hiddenLayers);
  return result.found() ? result.entityIndex : kNoEntity;
}

}  // namespace dwgcore
