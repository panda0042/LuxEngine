#include <LuxEditor/Scene/EditorDocument.hpp>
#include <LuxEditor/Scene/SelectionTransform.hpp>
#include <LuxEditor/Viewport/CameraGizmos.hpp>
#include <LuxEditor/Viewport/EngineSceneRenderer.hpp>
#include <LuxEditor/Viewport/ModelViewportGeometry.hpp>
#include <LuxEditor/Viewport/SceneViewport3D.hpp>
#include <LuxEditor/Viewport/ViewportCamera3D.hpp>
#include <LuxEngine/Assets/AssetManager.hpp>
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <LuxEngine/ECS/ECS.hpp>
#include <LuxUI/Widgets.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <limits>
#include <numbers>
#include <vector>

namespace LuxEditor {
namespace {
bool SameLifetime(const std::weak_ptr<int>& first, const std::weak_ptr<int>& second) {
    return !first.owner_before(second) && !second.owner_before(first);
}

bool ModelingDestructiveKey(const LuxUI::KeyEvent& event) {
    return event.matches(LuxUI::KeySequence::Delete) || event.matches(LuxUI::KeySequence::Cut) ||
           event.key() == LuxUI::Flags::Key_Delete || event.key() == LuxUI::Flags::Key_Backspace;
}

LuxEngine::Mat4 BoundsModel(LuxEngine::Entity entity,
                            const EngineSceneRenderer* renderer = nullptr) {
    const auto world = entity.GetScene()->GetWorldMatrix(entity.GetId());
    if (entity.HasComponent<LuxEngine::MeshRendererComponent>()) {
        const auto& mesh = entity.GetComponent<LuxEngine::MeshRendererComponent>();
        LuxEngine::Vec3 minimum, maximum;
        const auto path = entity.GetScene()->ResolveAssetPath(mesh.meshPath);
        if (ModelViewportBounds(entity, minimum, maximum) ||
            (!mesh.meshPath.empty() && mesh.modelSubmesh < 0 &&
             ((renderer && renderer->GetMeshBounds(path, minimum, maximum)) ||
              LuxEngine::AssetManager::GetMeshBounds(path, minimum, maximum)))) {
            auto size = maximum - minimum;
            size.x = std::max<double>(size.x, .001f);
            size.y = std::max<double>(size.y, .001f);
            size.z = std::max<double>(size.z, .001f);
            return world * LuxEngine::Mat4::Translate((minimum + maximum) * .5f) *
                   LuxEngine::Mat4::Scale(size);
        }
        return world;
    }
    if (entity.HasComponent<LuxEngine::SpriteRendererComponent>())
        return world * LuxEngine::Mat4::Scale({1, 1, .02f});
    if (entity.HasComponent<LuxEngine::TilemapComponent>()) {
        const auto& map = entity.GetComponent<LuxEngine::TilemapComponent>();
        const double width = map.width * map.tileSize, height = map.height * map.tileSize;
        return world * LuxEngine::Mat4::Translate({width * .5f, height * .5f, 0}) *
               LuxEngine::Mat4::Scale({width, height, .04f});
    }
    return world;
}

LuxUI::PolygonF Outline(const std::vector<LuxUI::PointF>& points) {
    auto sorted = points;
    std::sort(sorted.begin(), sorted.end(), [](LuxUI::PointF a, LuxUI::PointF b) {
        return a.x() == b.x() ? a.y() < b.y() : a.x() < b.x();
    });
    if (sorted.size() < 3)
        return LuxUI::PolygonF();
    const auto cross = [](LuxUI::PointF a, LuxUI::PointF b, LuxUI::PointF c) {
        return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
    };
    LuxUI::PolygonF hull;
    for (const auto p : sorted) {
        while (hull.size() > 1 && cross(hull[hull.size() - 2], hull.last(), p) <= 0)
            hull.removeLast();
        hull << p;
    }
    const auto lower = hull.size();
    for (auto it = sorted.rbegin() + 1; it != sorted.rend(); ++it) {
        while (hull.size() > lower && cross(hull[hull.size() - 2], hull.last(), *it) <= 0)
            hull.removeLast();
        hull << *it;
    }
    hull.removeLast();
    return hull;
}

LuxEngine::Vec3 TransformCorner(const LuxEngine::Mat4& model, LuxEngine::Vec3 point) {
    const auto& m = model.elements;
    return {m[0] * point.x + m[4] * point.y + m[8] * point.z + m[12],
            m[1] * point.x + m[5] * point.y + m[9] * point.z + m[13],
            m[2] * point.x + m[6] * point.y + m[10] * point.z + m[14]};
}
} // namespace

SceneViewport3D::SceneViewport3D(
    LuxUI::Widget* parent, EditorDocument& document,
    std::function<void(std::optional<LuxEngine::uint32>)> onSelect,
    std::function<void(LuxEngine::uint32, const LuxEngine::TransformComponent&)> onTransform,
    std::function<void()> onBeginEdit, std::function<void()> onEndEdit,
    std::shared_ptr<EngineSceneRenderer> renderer)
    : LuxUI::Widget(parent), document_(document), onSelect_(std::move(onSelect)),
      onTransform_(std::move(onTransform)), onBeginEdit_(std::move(onBeginEdit)),
      onEndEdit_(std::move(onEndEdit)), engineRenderer_(std::move(renderer)) {
    setFocusPolicy(LuxUI::Flags::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(300, 200);
    cameraTimer_.setInterval(16);
    connect(&cameraTimer_, &LuxUI::Timer::timeout, this, [this] { AdvanceFlyCamera(); });
    cameraTick_ = std::chrono::steady_clock::now();
    cameraTimer_.start();
}

void SceneViewport3D::SetCancelEditCallback(std::function<void()> callback) {
    onCancelEdit_ = std::move(callback);
}

void SceneViewport3D::CancelInteraction() {
    const bool editing = dragging_;
    const bool modeling = modelingDrag_;
    if (modeling) {
        modelingMesh_ = std::move(modelingInitialMesh_);
        modelingDrag_ = false;
        modelingChanged_ = false;
        if (engineRenderer_)
            engineRenderer_->ClearMeshPreview();
    }
    orbiting_ = panning_ = dragging_ = marquee_ = false;
    orbitDrag_ = false;
    flyFast_ = false;
    flyKeys_.clear();
    const auto id = dragId_;
    dragId_ = 0;
    axis_ = -1;
    axisGesture_ = false;
    pointerCapture_.End();
    if (mouseGrabber() == this)
        releaseMouse();
    if (editing && !modeling) {
        if (onCancelEdit_) {
            onCancelEdit_();
        } else if (auto* scene = document_.GetScene(dragTab_);
                   scene && !dragLifetime_.expired() &&
                   SameLifetime(dragLifetime_, scene->Lifetime()) && scene->IsAlive(id)) {
            LuxEngine::TransformComponent original;
            original.position = initialPosition_;
            original.rotation = initialRotation_;
            original.scale = initialScale_;
            scene->SetWorldTransform(id, original);
        }
    }
    dragSelection_.clear();
    dragLifetime_.reset();
    update();
}

void SceneViewport3D::focusOutEvent(LuxUI::FocusEvent* event) {
    CancelInteraction();
    LuxUI::Widget::focusOutEvent(event);
}

void SceneViewport3D::FrameBounds(bool selectedOnly) {
    UseEditorProjection();
    LuxEngine::Vec3 minimum{INFINITY, INFINITY, INFINITY};
    LuxEngine::Vec3 maximum{-INFINITY, -INFINITY, -INFINITY};
    for (auto entity : document_.GetScene().GetEntities()) {
        if (entity.HasComponent<LuxEngine::ModelAnimationComponent>() &&
            !entity.HasComponent<LuxEngine::MeshRendererComponent>() &&
            !entity.HasComponent<LuxEngine::CameraComponent>())
            continue;
        bool selected = document_.IsSelected(entity.GetId());
        for (auto parent = entity.GetScene()->GetParent(entity.GetId());
             selectedOnly && !selected && parent; parent = entity.GetScene()->GetParent(parent))
            selected = document_.IsSelected(parent);
        if (!entity.HasComponent<LuxEngine::TransformComponent>() || (selectedOnly && !selected))
            continue;
        const auto model = BoundsModel(entity, engineRenderer_.get());
        for (int corner = 0; corner < 8; ++corner) {
            const auto point = TransformCorner(
                model, {corner & 1 ? .5f : -.5f, corner & 2 ? .5f : -.5f, corner & 4 ? .5f : -.5f});
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
                continue;
            minimum = {std::min(minimum.x, point.x), std::min(minimum.y, point.y),
                       std::min(minimum.z, point.z)};
            maximum = {std::max(maximum.x, point.x), std::max(maximum.y, point.y),
                       std::max(maximum.z, point.z)};
        }
    }
    if (!std::isfinite(minimum.x))
        return;
    focus_ = (minimum + maximum) * .5f;
    const auto extent = maximum - minimum;
    const double radius = std::hypot(extent.x, extent.y, extent.z) * .5;
    const double aspect = double(std::max(1, width())) / std::max(1, height());
    const double halfFov =
        std::atan(std::tan(LuxEngine::ToRadians(viewFovDegrees_) * .5) * std::min(1.0, aspect));
    distance_ = std::clamp(radius / std::sin(halfFov) * 1.2, 1.0, 100000000000000.0);
    update();
}

void SceneViewport3D::FocusSelection() {
    UseEditorProjection();
    if (ModelingActive() && !modelingSelection_.vertices.empty()) {
        const auto world = document_.GetScene().GetWorldMatrix(modelingEntity_);
        focus_ = ModelingPivot(modelingMesh_, modelingSelection_, world);
        double radius = 0;
        for (const auto id : modelingSelection_.vertices)
            if (id < modelingMesh_.vertices.size()) {
                const auto delta =
                    TransformCorner(world, modelingMesh_.vertices[id].position) - focus_;
                radius = std::max(radius, double(std::sqrt(delta.Dot(delta))));
            }
        const double aspect = double(std::max(1, width())) / std::max(1, height());
        const double halfFov =
            std::atan(std::tan(LuxEngine::ToRadians(viewFovDegrees_) * .5) * std::min(1.0, aspect));
        distance_ = std::clamp(radius / std::sin(halfFov) * 1.2, 1.0, 100000000000000.0);
        update();
        return;
    }
    FrameBounds(true);
}

void SceneViewport3D::FrameAll() {
    FrameBounds(false);
}

void SceneViewport3D::SetViewPreset(ViewPreset preset) {
    CancelInteraction();
    preset_ = preset;
    UseEditorProjection();
    switch (preset) {
    case ViewPreset::Front:
        yaw_ = 0;
        pitch_ = 0;
        break;
    case ViewPreset::Right:
        yaw_ = std::numbers::pi / 2;
        pitch_ = 0;
        break;
    case ViewPreset::Top:
        yaw_ = 0;
        pitch_ = -std::numbers::pi / 2;
        break;
    case ViewPreset::Perspective:
        yaw_ = .65;
        pitch_ = -.48;
        break;
    }
    update();
}

void SceneViewport3D::SetGridVisible(bool visible) {
    gridVisible_ = visible;
    update();
}

void SceneViewport3D::paintEvent(LuxUI::PaintEvent*) {
    // Preview entity IDs are scene-local. A document change must clear the old override before
    // rendering a different scene that may reuse the same numeric ID.
    if (modelingEntity_ && !ModelingActive()) {
        if (modelingDrag_)
            CancelInteraction();
        if (engineRenderer_)
            engineRenderer_->ClearMeshPreview();
    }
    // Decouple GPU render/readback phase from QPainter lifecycle.
    // Vulkan offscreen rendering must complete before QPainter opens on this QWidget
    // to prevent re-entrant Qt event loop message dispatch from invalidating the raster paint
    // engine.
    engineFrame_ = false;
    if (EngineSceneRenderer::Allowed()) {
        if (!engineRenderer_)
            engineRenderer_ = std::make_shared<EngineSceneRenderer>();
        const qreal ratio = devicePixelRatioF();
        const int pxW = static_cast<int>(std::lround(width() * ratio));
        const int pxH = static_cast<int>(std::lround(height() * ratio));
        if (pxW > 0 && pxH > 0) {
            const auto renderCamera = GetViewCamera();
            if (engineRenderer_->Render3D(document_.GetScene(), pxW, pxH, focus_, yaw_, pitch_,
                                          distance_, cachedFrame_, &cachedBackground_,
                                          &renderCamera)) {
                engineFrame_ = true;
            }
        }
    }

    LuxUI::Painter painter(this);
    if (!painter.isActive())
        return;

    painter.fillRect(rect(), LuxUI::Color(29, 30, 33));
    if (engineFrame_ && !cachedBackground_.isNull())
        painter.drawImage(rect(), cachedBackground_);
    painter.setRenderHint(LuxUI::Painter::Antialiasing);

    const auto camera = GetViewCamera();
    const auto project = [&](LuxEngine::Vec3 point) {
        return ProjectViewportPoint(camera, size(), point);
    };
    const int gridAlpha = 255;
    auto line = [gridAlpha](LuxUI::Color color) {
        color.setAlpha(gridAlpha);
        return color;
    };
    painter.save();
    if (!engineFrame_) {
        LuxUI::PainterPath visibleGrid;
        visibleGrid.addRect(rect());
        for (auto entity : document_.GetScene().GetEntities()) {
            if (!entity.HasComponent<LuxEngine::TransformComponent>() ||
                !(entity.HasComponent<LuxEngine::MeshRendererComponent>() ||
                  entity.HasComponent<LuxEngine::SpriteRendererComponent>() ||
                  entity.HasComponent<LuxEngine::TilemapComponent>()))
                continue;
            std::vector<LuxUI::PointF> points;
            const auto model = BoundsModel(entity, engineFrame_ ? engineRenderer_.get() : nullptr);
            for (int corner = 0; corner < 8; ++corner) {
                auto point = project(
                    TransformCorner(model, {corner & 1 ? .5f : -.5f, corner & 2 ? .5f : -.5f,
                                            corner & 4 ? .5f : -.5f}));
                if (point)
                    points.push_back(*point);
            }
            LuxUI::PainterPath object;
            object.addPolygon(Outline(points));
            visibleGrid = visibleGrid.subtracted(object);
        }
        painter.setClipPath(visibleGrid);
    }
    if (gridVisible_) {
        const double spacing = ViewportGridSpacing(
            distance_ * 2 * std::tan(LuxEngine::ToRadians(viewFovDegrees_) * .5) /
            std::max(1, height()));
        const bool front = preset_ == ViewPreset::Front;
        const bool side = preset_ == ViewPreset::Right;
        const double firstCenter = std::round((side ? focus_.z : focus_.x) / spacing) * spacing;
        const double secondCenter =
            std::round((front || side ? focus_.y : focus_.z) / spacing) * spacing;
        const double extent = spacing * 48;
        const auto point = [&](double first, double second) {
            if (front)
                return LuxEngine::Vec3{double(first), double(second), focus_.z};
            if (side)
                return LuxEngine::Vec3{focus_.x, double(second), double(first)};
            return LuxEngine::Vec3{double(first), 0, double(second)};
        };
        const auto gridLine = [&](double coordinate, bool first) {
            const auto segment =
                ProjectViewportSegment(camera, size(),
                                       first ? point(coordinate, secondCenter - extent)
                                             : point(firstCenter - extent, coordinate),
                                       first ? point(coordinate, secondCenter + extent)
                                             : point(firstCenter + extent, coordinate));
            if (!segment)
                return;
            const double index = std::round(coordinate / spacing);
            LuxUI::Color color = std::abs(std::remainder(index, 5.0)) < .1
                                     ? LuxUI::Color(75, 77, 82)
                                     : LuxUI::Color(47, 49, 53);
            if (std::abs(coordinate) < spacing * .01)
                color =
                    first ? (front || side ? LuxUI::Color(78, 135, 92) : LuxUI::Color(75, 105, 155))
                          : (side ? LuxUI::Color(75, 105, 155) : LuxUI::Color(155, 75, 77));
            painter.setPen(LuxUI::Pen(line(color), std::abs(coordinate) < spacing * .01 ? 1.5 : 1));
            painter.drawLine(*segment);
        };
        for (int unit = -48; unit <= 48; ++unit) {
            gridLine(firstCenter + unit * spacing, true);
            gridLine(secondCenter + unit * spacing, false);
        }
    }
    painter.restore();
    if (engineFrame_ && !cachedFrame_.isNull())
        painter.drawImage(rect(), cachedFrame_);
    if (!engineFrame_) {
        auto& scene = document_.GetScene();
        const auto forward = camera.GetTarget() - camera.GetPosition();

        struct PreviewSprite {
            const LuxEngine::SpriteRendererComponent* sprite;
            LuxUI::PolygonF shape;
            double depth;
        };

        std::vector<PreviewSprite> sprites;
        for (auto entity : scene.GetEntities()) {
            const auto* sprite = entity.TryGetComponent<LuxEngine::SpriteRendererComponent>();
            if (!sprite || sprite->texturePath.empty() ||
                !entity.HasComponent<LuxEngine::TransformComponent>() ||
                entity.HasComponent<LuxEngine::MeshRendererComponent>())
                continue;
            const auto world = scene.GetWorldMatrix(entity.GetId());
            LuxUI::PolygonF shape;
            for (const LuxEngine::Vec3 point :
                 {LuxEngine::Vec3{-.5, .5, 0}, {.5, .5, 0}, {.5, -.5, 0}, {-.5, -.5, 0}}) {
                const auto projected = project(world.TransformPoint(point));
                if (!projected)
                    break;
                shape << *projected;
            }
            const auto depth = (world.TransformPoint({}) - camera.GetPosition()).Dot(forward);
            if (shape.size() == 4 && std::isfinite(depth))
                sprites.push_back({sprite, std::move(shape), depth});
        }
        std::stable_sort(sprites.begin(), sprites.end(), [](const auto& left, const auto& right) {
            return left.depth > right.depth;
        });
        const auto exposure = scene.GetSettings().exposure;
        for (const auto& item : sprites) {
            const auto color = item.sprite->color;
            spriteImages_.Draw(
                painter, scene.ResolveAssetPath(item.sprite->texturePath), *item.sprite,
                {color.x * exposure, color.y * exposure, color.z * exposure, color.w}, item.shape);
        }
    }
    if (engineFrame_ && engineRenderer_ && !engineRenderer_->LastError().isEmpty()) {
        const auto message = painter.fontMetrics().elidedText(
            engineRenderer_->LastError(), LuxUI::Flags::ElideMiddle, std::max(1, width() - 32));
        painter.fillRect(LuxUI::Rect(8, 8, std::max(1, width() - 16), 30),
                         LuxUI::Color(80, 24, 28, 225));
        painter.setPen(LuxUI::Color(255, 210, 210));
        painter.drawText(LuxUI::Rect(16, 8, std::max(1, width() - 32), 30),
                         LuxUI::Flags::AlignVCenter, message);
    }
    const auto origin = project({0, 0, 0});
    for (const auto& [tip, color] : std::array<std::pair<LuxEngine::Vec3, LuxUI::Color>, 3>{
             {{{2, 0, 0}, LuxUI::Color(218, 97, 99)},
              {{0, 2, 0}, LuxUI::Color(105, 190, 132)},
              {{0, 0, 2}, LuxUI::Color(102, 151, 232)}}}) {
        auto end = project(tip);
        if (origin && end) {
            painter.setPen(LuxUI::Pen(color, 3));
            painter.drawLine(*origin, *end);
        }
    }
    std::vector<LuxUI::RectF> occupiedLabels;
    for (LuxEngine::Entity entity : document_.GetScene().GetEntities()) {
        if (!entity.HasComponent<LuxEngine::TransformComponent>())
            continue;
        if (ModelingActive() && entity.GetId() == modelingEntity_)
            continue;
        const auto matrix = entity.GetScene()->GetWorldMatrix(entity.GetId());
        if (std::any_of(std::begin(matrix.elements), std::end(matrix.elements),
                        [](double value) { return !std::isfinite(value); }))
            continue;
        const bool sprite = entity.HasComponent<LuxEngine::SpriteRendererComponent>();
        const bool mesh = entity.HasComponent<LuxEngine::MeshRendererComponent>();
        if (entity.HasComponent<LuxEngine::CameraComponent>() && !sprite && !mesh &&
            !entity.HasComponent<LuxEngine::TilemapComponent>())
            continue;
        const bool active = document_.IsSelected(entity.GetId());
        if (engineFrame_ && !active)
            continue;
        LuxUI::Color color = active   ? LuxUI::Color(248, 197, 91)
                             : mesh   ? LuxUI::Color(117, 183, 223)
                             : sprite ? LuxUI::Color(130, 205, 158)
                                      : LuxUI::Color(176, 187, 201);
        if (engineFrame_ && !active)
            color.setAlpha(120);
        const LuxEngine::Mat4 model =
            BoundsModel(entity, engineFrame_ ? engineRenderer_.get() : nullptr);
        const LuxEngine::Vec3 boxCenter = TransformCorner(model, {});
        std::array<std::optional<LuxUI::PointF>, 8> corners;
        for (size_t i = 0; i < 8; ++i)
            corners[i] = project(TransformCorner(
                model, {(i & 1) ? .5f : -.5f, (i & 2) ? .5f : -.5f, (i & 4) ? .5f : -.5f}));
        painter.setPen(LuxUI::Pen(color, active ? 3 : 2));
        for (const auto [a, b] : std::array<std::pair<int, int>, 12>{{{0, 1},
                                                                      {0, 2},
                                                                      {1, 3},
                                                                      {2, 3},
                                                                      {4, 5},
                                                                      {4, 6},
                                                                      {5, 7},
                                                                      {6, 7},
                                                                      {0, 4},
                                                                      {1, 5},
                                                                      {2, 6},
                                                                      {3, 7}}})
            if (corners[a] && corners[b])
                painter.drawLine(*corners[a], *corners[b]);
        auto center = project(boxCenter);
        if (center) {
            painter.setPen(color);
            const LuxUI::String label =
                entity.HasComponent<LuxEngine::TagComponent>()
                    ? LuxUI::String::fromUtf8(entity.GetComponent<LuxEngine::TagComponent>().tag)
                    : LUX_UI_TEXT("#%1").arg(entity.GetId());
            const double textHeight = painter.fontMetrics().height();
            LuxUI::RectF labelRect(center->x() + 9, center->y() - 10 - textHeight,
                                   painter.fontMetrics().horizontalAdvance(label), textHeight);
            for (int attempt = 0; attempt < 8; ++attempt) {
                if (std::none_of(occupiedLabels.begin(), occupiedLabels.end(),
                                 [&labelRect](const LuxUI::RectF& other) {
                                     return labelRect.intersects(other);
                                 }))
                    break;
                labelRect.translate(0, -textHeight - 2);
            }
            occupiedLabels.push_back(labelRect);
            painter.drawText(labelRect.bottomLeft(), label);
        }
    }
    if (ModelingActive())
        DrawModelingOverlay(painter, modelingMesh_, modelingSelection_,
                            document_.GetScene().GetWorldMatrix(modelingEntity_), camera, size(),
                            modelingMode_);
    DrawCameraGizmos(painter, document_.GetScene(), camera, size(), document_.GetSelection());
    DrawGizmo(painter);
    if (marquee_) {
        painter.setPen(LuxUI::Pen(LuxUI::Color(91, 163, 230), 1, LuxUI::Flags::DashLine));
        painter.setBrush(LuxUI::Color(70, 140, 215, 35));
        painter.drawRect(LuxUI::RectF(marqueeStart_, marqueeEnd_).normalized());
    }
}

namespace {
constexpr std::array<LuxEngine::Vec3, 3> GizmoAxes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};

LuxEngine::Vec3 GizmoDirection(const LuxEngine::Mat4& world, int axis) {
    const auto* column = &world.elements[axis * 4];
    const auto direction = LuxEngine::Vec3{column[0], column[1], column[2]}.Normalized();
    return direction.Dot(direction) > .5f ? direction : GizmoAxes[axis];
}

LuxUI::Color GizmoColor(int axis) {
    return axis == 0   ? LuxUI::Color(222, 92, 89)
           : axis == 1 ? LuxUI::Color(101, 193, 121)
                       : LuxUI::Color(96, 152, 232);
}

double SegmentDistance(LuxUI::PointF point, LuxUI::LineF line) {
    const LuxUI::PointF direction = line.p2() - line.p1();
    const double lengthSquared = LuxUI::PointF::dotProduct(direction, direction);
    const double t =
        lengthSquared > .001
            ? std::clamp(LuxUI::PointF::dotProduct(point - line.p1(), direction) / lengthSquared,
                         0.0, 1.0)
            : 0;
    const auto nearest = line.p1() + direction * t;
    return std::hypot(point.x() - nearest.x(), point.y() - nearest.y());
}

double GizmoLength(const LuxEngine::PerspectiveCamera& camera, LuxEngine::Vec3 position,
                   int height) {
    const auto forward = (camera.GetTarget() - camera.GetPosition()).Normalized();
    const double depth = (position - camera.GetPosition()).Dot(forward);
    return std::max(.001, depth * 2 / camera.GetProjectionMatrix().elements[5] * 74 /
                              std::max(1, height));
}

LuxEngine::Vec3 RingPoint(int axis, double angle, double radius) {
    const double a = double(std::cos(angle)) * radius;
    const double b = double(std::sin(angle)) * radius;
    return axis == 0   ? LuxEngine::Vec3{0, a, b}
           : axis == 1 ? LuxEngine::Vec3{a, 0, b}
                       : LuxEngine::Vec3{a, b, 0};
}

LuxEngine::Mat4 ModelingAroundPivot(const LuxEngine::Mat4& delta, const LuxEngine::Mat4& basis,
                                    LuxEngine::Vec3 pivot) {
    LuxEngine::Mat4 inverseBasis;
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            inverseBasis.elements[column * 4 + row] = basis.elements[row * 4 + column];
    return LuxEngine::Mat4::Translate(pivot) * basis * delta * inverseBasis *
           LuxEngine::Mat4::Translate(pivot * -1);
}
} // namespace

int SceneViewport3D::HitGizmo(LuxUI::PointF point) const {
    if (tool_ != EditorTool::Move && tool_ != EditorTool::Rotate && tool_ != EditorTool::Scale)
        return -1;
    auto selected = document_.GetSelected();
    if (!selected || !selected.HasComponent<LuxEngine::TransformComponent>())
        return -1;
    if (ModelingActive() && modelingSelection_.vertices.empty())
        return -1;
    const auto position = GizmoPosition();
    const auto basis = GizmoBasis();
    const auto camera = GetViewCamera();
    const double length = double(GizmoLength(camera, position, height()));
    if (const auto center = ProjectViewportPoint(camera, size(), position);
        center && std::hypot(point.x() - center->x(), point.y() - center->y()) < 12)
        return -1;
    int axis = -1;
    double best = 9;
    for (int candidate = 0; candidate < 3; ++candidate) {
        const int segments = tool_ == EditorTool::Rotate ? 72 : 1;
        for (int index = 0; index < segments; ++index) {
            const auto a =
                tool_ == EditorTool::Rotate
                    ? position +
                          TransformCorner(
                              basis,
                              RingPoint(candidate, index * 2 * std::numbers::pi / segments, length))
                    : position + GizmoDirection(basis, candidate) * (length * .15f);
            const auto b =
                tool_ == EditorTool::Rotate
                    ? position + TransformCorner(
                                     basis, RingPoint(candidate,
                                                      (index + 1) * 2 * std::numbers::pi / segments,
                                                      length))
                    : position + GizmoDirection(basis, candidate) * length;
            const auto projected = ProjectViewportSegment(camera, size(), a, b);
            if (projected && projected->length() > .1) {
                const double distance = SegmentDistance(point, *projected);
                if (distance < best) {
                    best = distance;
                    axis = candidate;
                }
            }
        }
    }
    return axis;
}

void SceneViewport3D::DrawGizmo(LuxUI::Painter& painter) const {
    if (tool_ != EditorTool::Move && tool_ != EditorTool::Rotate && tool_ != EditorTool::Scale)
        return;
    auto selected = document_.GetSelected();
    if (!selected || !selected.HasComponent<LuxEngine::TransformComponent>())
        return;
    if (ModelingActive() && modelingSelection_.vertices.empty())
        return;
    const auto position = GizmoPosition();
    const auto basis = GizmoBasis();
    const auto camera = GetViewCamera();
    const double length = double(GizmoLength(camera, position, height()));
    painter.save();
    painter.setBrush(LuxUI::Flags::NoBrush);
    for (int axis = 0; axis < 3; ++axis) {
        const LuxUI::Color color = axis == axis_ ? LuxUI::Color(255, 204, 91) : GizmoColor(axis);
        painter.setPen(LuxUI::Pen(color, axis == axis_ ? 3 : 2));
        if (tool_ == EditorTool::Rotate) {
            for (int index = 0; index < 72; ++index) {
                const auto segment = ProjectViewportSegment(
                    camera, size(),
                    position +
                        TransformCorner(basis,
                                        RingPoint(axis, index * 2 * std::numbers::pi / 72, length)),
                    position + TransformCorner(
                                   basis, RingPoint(axis, (index + 1) * 2 * std::numbers::pi / 72,
                                                    length)));
                if (segment)
                    painter.drawLine(*segment);
            }
        } else {
            const auto end = position + GizmoDirection(basis, axis) * length;
            const auto segment = ProjectViewportSegment(camera, size(), position, end);
            if (!segment || segment->length() < 6)
                continue;
            painter.drawLine(*segment);
            const LuxUI::PointF tip = segment->p2();
            painter.setBrush(color);
            if (tool_ == EditorTool::Scale) {
                painter.drawRect(LuxUI::RectF(tip - LuxUI::PointF(4, 4), LuxUI::SizeF(8, 8)));
            } else {
                const double angle = std::atan2(segment->dy(), segment->dx());
                const LuxUI::PointF back(std::cos(angle) * 10, std::sin(angle) * 10);
                const LuxUI::PointF side(-std::sin(angle) * 4, std::cos(angle) * 4);
                painter.drawPolygon(LuxUI::PolygonF{tip, tip - back + side, tip - back - side});
            }
            painter.drawText(tip + LuxUI::PointF(7, -5), LuxUI::String(LuxUI::Char('X' + axis)));
            painter.setBrush(LuxUI::Flags::NoBrush);
        }
    }
    if (auto center = ProjectViewportPoint(camera, size(), position)) {
        painter.setPen(LuxUI::Pen(LuxUI::Color(235, 235, 235), 1));
        painter.setBrush(LuxUI::Color(70, 72, 77));
        painter.drawRect(LuxUI::RectF(*center - LuxUI::PointF(4, 4), LuxUI::SizeF(8, 8)));
    }
    painter.restore();
}

LuxEngine::Mat4 SceneViewport3D::GizmoBasis() const {
    if (dragging_)
        return initialBasis_;
    if (document_.GetTransformSpace() == TransformSpace::World)
        return LuxEngine::Mat4::Identity();
    const auto transform = GetSelectionTransformPivot(document_);
    return LuxEngine::Mat4::RotateZ(transform.rotation.z) *
           LuxEngine::Mat4::RotateY(transform.rotation.y) *
           LuxEngine::Mat4::RotateX(transform.rotation.x);
}

LuxEngine::Vec3 SceneViewport3D::GizmoPosition() const {
    if (ModelingActive())
        return ModelingPivot(modelingMesh_, modelingSelection_,
                             document_.GetScene().GetWorldMatrix(modelingEntity_));
    return GetSelectionPivot(document_);
}

void SceneViewport3D::BeginDrag(LuxEngine::uint32 id, LuxUI::PointF point) {
    auto selected = document_.GetSelected();
    if (!selected || selected.GetId() != id ||
        !selected.HasComponent<LuxEngine::TransformComponent>())
        return;
    LuxEngine::TransformComponent transform;
    try {
        transform = selected.GetScene()->GetWorldTransform(id);
    } catch (const std::exception&) {
        return;
    }
    const bool modeling = ModelingActive();
    if (modeling && modelingSelection_.vertices.empty())
        return;
    initialPivot_ = modeling ? GizmoPosition() : GetSelectionPivot(document_);
    initialBasis_ = GizmoBasis();
    dragSelection_ = document_.GetSelection();
    dragTab_ = document_.GetActiveTabId();
    dragSpace_ = static_cast<int>(document_.GetTransformSpace());
    dragPivotMode_ = static_cast<int>(document_.GetSelectionPivotMode());
    dragLifetime_ = document_.GetScene().Lifetime();
    dragId_ = id;
    dragStart_ = point;
    initialPosition_ = transform.position;
    initialRotation_ = transform.rotation;
    initialScale_ = transform.scale;
    dragging_ = true;
    modelingDrag_ = modeling;
    modelingChanged_ = false;
    if (modeling) {
        modelingInitialMesh_ = modelingMesh_;
        modelingWorld_ = document_.GetScene().GetWorldMatrix(id);
    } else {
        onBeginEdit_();
    }
    if (isVisible())
        grabMouse();
}

bool SceneViewport3D::event(LuxUI::Event* event) {
    if (event->type() == LuxUI::Event::ContextMenu) {
        // RMB belongs to viewport navigation and must not open the main-window panel menu.
        event->accept();
        return true;
    }
    if (event->type() == LuxUI::Event::ShortcutOverride) {
        const auto* key = static_cast<LuxUI::KeyEvent*>(event);
        if (ModelingActive() &&
            (key->matches(LuxUI::KeySequence::SelectAll) || ModelingDestructiveKey(*key))) {
            event->accept();
            return true;
        }
        if (orbiting_ && !orbitDrag_ &&
            (key->key() == 'W' || key->key() == 'A' || key->key() == 'S' || key->key() == 'D' ||
             key->key() == 'Q' || key->key() == 'E')) {
            event->accept();
            return true;
        }
        if (key->modifiers() == LuxUI::Flags::NoModifier &&
            (key->key() == LuxUI::Flags::Key_X || key->key() == LuxUI::Flags::Key_Y ||
             key->key() == LuxUI::Flags::Key_Z || key->key() == LuxUI::Flags::Key_Escape)) {
            event->accept();
            return true;
        }
    }
    if ((event->type() == LuxUI::Event::Hide || event->type() == LuxUI::Event::WindowDeactivate ||
         event->type() == LuxUI::Event::UngrabMouse) &&
        (dragging_ || marquee_ || orbiting_ || panning_ || !flyKeys_.empty()))
        CancelInteraction();
    return LuxUI::Widget::event(event);
}

void SceneViewport3D::keyPressEvent(LuxUI::KeyEvent* event) {
    if (ModelingActive()) {
        if (event->matches(LuxUI::KeySequence::SelectAll)) {
            ModelingSelection selection;
            auto& ids =
                modelingMode_ == ModelingEditMode::Face ? selection.faces : selection.vertices;
            const auto count = modelingMode_ == ModelingEditMode::Face
                                   ? modelingMesh_.indices.size() / 3
                                   : modelingMesh_.vertices.size();
            ids.reserve(count);
            for (LuxEngine::uint32 id = 0; id < count; ++id)
                ids.push_back(id);
            SetModelingSelection(selection);
            event->accept();
            return;
        }
        if (ModelingDestructiveKey(*event)) {
            // 아직 정점·면 삭제/잘라내기는 미구현입니다. 오브젝트 삭제 명령으로 전달하지 않습니다.
            const auto message = LUX_UI_TEXT("정점·면 삭제와 잘라내기는 아직 개발 중입니다.");
            setToolTip(message);
            LuxUI::ToolTip::showText(mapToGlobal(rect().center()), message, this, rect(), 2500);
            event->accept();
            return;
        }
    }
    if (orbiting_ && !orbitDrag_ && event->key() == LuxUI::Flags::Key_Shift) {
        flyFast_ = true;
        event->accept();
        return;
    }
    if (orbiting_ && !orbitDrag_ &&
        (event->key() == 'W' || event->key() == 'A' || event->key() == 'S' || event->key() == 'D' ||
         event->key() == 'Q' || event->key() == 'E')) {
        flyKeys_.insert(event->key());
        flyFast_ = event->modifiers() & LuxUI::Flags::ShiftModifier;
        event->accept();
        return;
    }
    if (event->key() == LuxUI::Flags::Key_Escape) {
        CancelInteraction();
        event->accept();
        return;
    }
    if (!(event->modifiers() & (LuxUI::Flags::ControlModifier | LuxUI::Flags::AltModifier |
                                LuxUI::Flags::MetaModifier))) {
        switch (event->key()) {
        case LuxUI::Flags::Key_F:
            FocusSelection();
            return;
        case LuxUI::Flags::Key_Home:
            FrameAll();
            return;
        case LuxUI::Flags::Key_1:
            SetViewPreset(ViewPreset::Front);
            return;
        case LuxUI::Flags::Key_3:
            SetViewPreset(ViewPreset::Right);
            return;
        case LuxUI::Flags::Key_7:
            SetViewPreset(ViewPreset::Top);
            return;
        case LuxUI::Flags::Key_5:
            SetViewPreset(ViewPreset::Perspective);
            return;
        case LuxUI::Flags::Key_X:
            axis_ = axis_ == 0 ? -1 : 0;
            update();
            return;
        case LuxUI::Flags::Key_Y:
            axis_ = axis_ == 1 ? -1 : 1;
            update();
            return;
        case LuxUI::Flags::Key_Z:
            axis_ = axis_ == 2 ? -1 : 2;
            update();
            return;
        default:
            break;
        }
    }
    LuxUI::Widget::keyPressEvent(event);
}

void SceneViewport3D::NotifySelection() {
    const auto tab = document_.GetActiveTabId();
    const auto lifetime = document_.GetScene().Lifetime();
    const auto selection = document_.GetSelection();
    const auto primary = document_.GetSelectedId(tab);
    onSelect_(primary);
    // Keep callbacks written for the former single-selection API compatible.
    if (document_.GetActiveTabId() == tab && !lifetime.expired() &&
        SameLifetime(lifetime, document_.GetScene().Lifetime()))
        document_.SetSelection(selection, primary);
    update();
}

void SceneViewport3D::SelectRectangle(LuxUI::RectF rectangle,
                                      LuxUI::Flags::KeyboardModifiers modifiers) {
    const auto camera = GetViewCamera();
    std::vector<LuxEngine::uint32> hits;
    rectangle = rectangle.normalized().intersected(LuxUI::RectF(rect()));
    for (auto entity : document_.GetScene().GetEntities()) {
        if (!entity.HasComponent<LuxEngine::TransformComponent>())
            continue;
        const auto model = BoundsModel(entity, engineFrame_ ? engineRenderer_.get() : nullptr);
        std::vector<LuxUI::PointF> points;
        for (int corner = 0; corner < 8; ++corner) {
            const LuxEngine::Vec3 first{corner & 1 ? .5f : -.5f, corner & 2 ? .5f : -.5f,
                                        corner & 4 ? .5f : -.5f};
            for (int axis = 0; axis < 3; ++axis) {
                const int other = corner ^ (1 << axis);
                if (other < corner)
                    continue;
                const LuxEngine::Vec3 second{other & 1 ? .5f : -.5f, other & 2 ? .5f : -.5f,
                                             other & 4 ? .5f : -.5f};
                if (auto edge =
                        ProjectViewportSegment(camera, size(), TransformCorner(model, first),
                                               TransformCorner(model, second))) {
                    points.push_back(edge->p1());
                    points.push_back(edge->p2());
                }
            }
        }
        if (points.empty())
            continue;
        const auto hull = Outline(points);
        if (hull.isEmpty())
            continue;
        LuxUI::PainterPath shape, area;
        shape.addPolygon(hull);
        area.addRect(rectangle);
        if (area.intersects(shape) || area.contains(hull.first()))
            hits.push_back(entity.GetId());
    }
    auto selection = modifiers & (LuxUI::Flags::ControlModifier | LuxUI::Flags::ShiftModifier)
                         ? document_.GetSelection()
                         : std::vector<LuxEngine::uint32>{};
    for (const auto id : hits) {
        const auto found = std::find(selection.begin(), selection.end(), id);
        if ((modifiers & LuxUI::Flags::ControlModifier) && found != selection.end())
            selection.erase(found);
        else if (found == selection.end())
            selection.push_back(id);
    }
    document_.SetSelection(selection);
    NotifySelection();
}

void SceneViewport3D::mousePressEvent(LuxUI::MouseEvent* event) {
    setFocus();
    lastMouse_ = event->position();
    const bool altOrbit = event->button() == LuxUI::Flags::LeftButton &&
                          (event->modifiers() & LuxUI::Flags::AltModifier);
    if (event->button() == LuxUI::Flags::RightButton ||
        event->button() == LuxUI::Flags::MiddleButton || altOrbit) {
        if (dragging_ || marquee_ || orbiting_ || panning_)
            CancelInteraction();
        orbiting_ = event->button() != LuxUI::Flags::MiddleButton;
        orbitButton_ = event->button();
        orbitDrag_ = orbiting_ && (event->modifiers() & LuxUI::Flags::AltModifier);
        flyFast_ = event->modifiers() & LuxUI::Flags::ShiftModifier;
        panning_ = event->button() == LuxUI::Flags::MiddleButton;
        if (orbiting_ && !orbitDrag_) {
            pointerCapture_.Begin(
                this,
                [this](LuxUI::PointF relative) {
                    if (orbiting_ && !orbitDrag_)
                        RotateView(relative);
                },
                [this] { CancelInteraction(); });
            (void)pointerCapture_.ConsumeMotion(event->position());
            ReportPointerLimitation();
        }
        return;
    }
    if (event->button() != LuxUI::Flags::LeftButton)
        return;
    if (dragging_ || marquee_)
        CancelInteraction();
    if (auto selected = document_.GetSelected();
        selected && selected.HasComponent<LuxEngine::TransformComponent>() &&
        !(event->modifiers() & (LuxUI::Flags::ControlModifier | LuxUI::Flags::ShiftModifier))) {
        const auto camera = GetViewCamera();
        const auto center = ProjectViewportPoint(camera, size(), GizmoPosition());
        if ((document_.GetSelection().size() > 1 ||
             (ModelingActive() && !modelingSelection_.vertices.empty())) &&
            center &&
            !(event->modifiers() & (LuxUI::Flags::ControlModifier | LuxUI::Flags::ShiftModifier)) &&
            LuxUI::LineF(*center, event->position()).length() < 12) {
            BeginDrag(selected.GetId(), event->position());
            return;
        }
        const int handle = HitGizmo(event->position());
        if (handle >= 0) {
            axis_ = handle;
            axisGesture_ = true;
            BeginDrag(selected.GetId(), event->position());
            update();
            return;
        }
    }
    if (ModelingActive()) {
        SelectModeling(event->position(), event->modifiers());
        if (!modelingSelection_.vertices.empty() &&
            !(event->modifiers() & (LuxUI::Flags::ControlModifier | LuxUI::Flags::ShiftModifier)) &&
            (tool_ == EditorTool::Select || tool_ == EditorTool::Move))
            BeginDrag(modelingEntity_, event->position());
        return;
    }
    std::optional<LuxEngine::uint32> nearest;
    const auto camera = GetViewCamera();
    const auto ray = MakeViewportRay3D(camera, size(), event->position());
    if (!ray)
        return;
    double best = std::numeric_limits<double>::infinity();
    const auto cameraMarker =
        PickCameraGizmo(document_.GetScene(), camera, size(), event->position());
    for (LuxEngine::Entity entity : document_.GetScene().GetEntities()) {
        if (!entity.HasComponent<LuxEngine::TransformComponent>())
            continue;
        if (entity.HasComponent<LuxEngine::ModelAnimationComponent>() &&
            !entity.HasComponent<LuxEngine::MeshRendererComponent>() &&
            !entity.HasComponent<LuxEngine::CameraComponent>())
            continue;
        const auto* mesh = entity.TryGetComponent<LuxEngine::MeshRendererComponent>();
        const bool cameraOnly = entity.HasComponent<LuxEngine::CameraComponent>() && !mesh &&
                                !entity.HasComponent<LuxEngine::SpriteRendererComponent>() &&
                                !entity.HasComponent<LuxEngine::TilemapComponent>();
        std::optional<double> markerDistance;
        if (cameraMarker && *cameraMarker == entity.GetId()) {
            const auto matrix = document_.GetScene().GetWorldMatrix(entity.GetId());
            const LuxEngine::Vec3 position{matrix.elements[12], matrix.elements[13],
                                           matrix.elements[14]};
            const double along = (position - ray->origin).Dot(ray->direction);
            if (std::isfinite(along) && along >= 0)
                markerDistance = along;
        }
        auto distance =
            cameraOnly ? markerDistance
            : mesh && (mesh->modelSubmesh >= 0 || LuxEngine::ModelAsset::IsGltfPath(mesh->meshPath))
                ? IntersectModelViewport(*ray, entity)
                : IntersectViewportBox(
                      *ray, BoundsModel(entity, engineFrame_ ? engineRenderer_.get() : nullptr));
        if (markerDistance && (!distance || *markerDistance < *distance))
            distance = markerDistance;
        if (!distance || *distance >= best)
            continue;
        const auto surface = ray->origin + ray->direction * static_cast<double>(*distance);
        if (!ProjectViewportPoint(camera, size(), surface))
            continue;
        best = *distance;
        nearest = entity.GetId();
    }
    if (!nearest) {
        dragTab_ = document_.GetActiveTabId();
        dragLifetime_ = document_.GetScene().Lifetime();
        marquee_ = true;
        marqueeStart_ = marqueeEnd_ = event->position();
        marqueeModifiers_ = event->modifiers();
        if (isVisible())
            grabMouse();
        update();
        return;
    }
    if (event->modifiers() & (LuxUI::Flags::ControlModifier | LuxUI::Flags::ShiftModifier)) {
        document_.ModifySelection(nearest, event->modifiers() & LuxUI::Flags::ControlModifier
                                               ? SelectionMode::Toggle
                                               : SelectionMode::Add);
        NotifySelection();
        return;
    }
    if (document_.IsSelected(*nearest))
        document_.SetSelection(document_.GetSelection(), nearest);
    else
        document_.ModifySelection(nearest, SelectionMode::Replace);
    NotifySelection();
    if (document_.IsSelected(*nearest))
        BeginDrag(*nearest, event->position());
}

void SceneViewport3D::mouseReleaseEvent(LuxUI::MouseEvent* event) {
    if (event->button() == orbitButton_) {
        orbiting_ = false;
        orbitDrag_ = false;
        flyFast_ = false;
        flyKeys_.clear();
        pointerCapture_.End();
    }
    if (event->button() == LuxUI::Flags::MiddleButton)
        panning_ = false;
    if (event->button() != LuxUI::Flags::LeftButton)
        return;
    if (marquee_) {
        if (dragLifetime_.expired() || document_.GetActiveTabId() != dragTab_ ||
            !SameLifetime(dragLifetime_, document_.GetScene().Lifetime())) {
            CancelInteraction();
            return;
        }
        marquee_ = false;
        marqueeEnd_ = event->position();
        if (mouseGrabber() == this)
            releaseMouse();
        if (LuxUI::LineF(marqueeStart_, marqueeEnd_).length() >= 4)
            SelectRectangle(LuxUI::RectF(marqueeStart_, marqueeEnd_), marqueeModifiers_);
        else if (!(marqueeModifiers_ &
                   (LuxUI::Flags::ControlModifier | LuxUI::Flags::ShiftModifier))) {
            document_.SetSelection({});
            NotifySelection();
        }
        update();
    }
    if (dragging_) {
        if (dragLifetime_.expired() || document_.GetActiveTabId() != dragTab_ ||
            !SameLifetime(dragLifetime_, document_.GetScene().Lifetime()) ||
            document_.GetSelection() != dragSelection_) {
            CancelInteraction();
            return;
        }
        dragging_ = false;
        dragId_ = 0;
        const bool modeling = modelingDrag_;
        modelingDrag_ = false;
        if (mouseGrabber() == this)
            releaseMouse();
        if (modeling) {
            const bool changed = modelingChanged_;
            modelingChanged_ = false;
            modelingInitialMesh_ = {};
            if (engineRenderer_)
                engineRenderer_->ClearMeshPreview();
            if (changed && onModelingCommit_) {
                const ModelingMesh mesh = modelingMesh_;
                const ModelingSelection selection = modelingSelection_;
                onModelingCommit_(mesh, selection);
            }
        } else {
            onEndEdit_();
        }
        if (axisGesture_)
            axis_ = -1;
        axisGesture_ = false;
        dragSelection_.clear();
        dragLifetime_.reset();
        update();
    }
}

void SceneViewport3D::mouseMoveEvent(LuxUI::MouseEvent* event) {
    const LuxUI::PointF delta = event->position() - lastMouse_;
    if (orbiting_ && !(event->buttons() & orbitButton_)) {
        orbiting_ = false;
        orbitDrag_ = false;
        flyFast_ = false;
        flyKeys_.clear();
        pointerCapture_.End();
    }
    if (panning_ && !(event->buttons() & LuxUI::Flags::MiddleButton))
        panning_ = false;
    if ((dragging_ || marquee_) && !(event->buttons() & LuxUI::Flags::LeftButton)) {
        CancelInteraction();
        return;
    }
    if (marquee_) {
        if (dragLifetime_.expired() || document_.GetActiveTabId() != dragTab_ ||
            !SameLifetime(dragLifetime_, document_.GetScene().Lifetime())) {
            CancelInteraction();
            return;
        }
        marqueeEnd_ = event->position();
        update();
        return;
    }
    if (orbiting_ && (event->buttons() & orbitButton_)) {
        if (orbitDrag_)
            RotateView(delta);
        else {
            if (const auto captured = pointerCapture_.ConsumeMotion(event->position()))
                RotateView(*captured);
            ReportPointerLimitation();
        }
    } else if (panning_ && (event->buttons() & LuxUI::Flags::MiddleButton)) {
        const auto camera = GetViewCamera();
        const auto& view = camera.GetViewMatrix().elements;
        const double scale = distance_ * 2 * std::tan(LuxEngine::ToRadians(viewFovDegrees_) * .5) /
                             std::max(1, height());
        const LuxEngine::Vec3 right{view[0], view[4], view[8]};
        const LuxEngine::Vec3 up{view[1], view[5], view[9]};
        focus_ += right * double(-delta.x() * scale) + up * double(delta.y() * scale);
        update();
    } else if (dragging_ && (event->buttons() & LuxUI::Flags::LeftButton)) {
        LuxEngine::Entity entity = document_.GetSelected();
        if (!entity || entity.GetId() != dragId_ ||
            !entity.HasComponent<LuxEngine::TransformComponent>() || dragLifetime_.expired() ||
            document_.GetActiveTabId() != dragTab_ ||
            !SameLifetime(dragLifetime_, document_.GetScene().Lifetime()) ||
            document_.GetSelection() != dragSelection_ ||
            static_cast<int>(document_.GetTransformSpace()) != dragSpace_ ||
            static_cast<int>(document_.GetSelectionPivotMode()) != dragPivotMode_) {
            CancelInteraction();
            return;
        }
        LuxEngine::TransformComponent value;
        try {
            (void)entity.GetScene()->GetWorldTransform(entity.GetId());
            value.position = initialPosition_;
            value.rotation = initialRotation_;
            value.scale = initialScale_;
        } catch (const std::exception&) {
            CancelInteraction();
            return;
        }
        const LuxUI::PointF drag = event->position() - dragStart_;
        LuxEngine::Mat4 modelingDelta;
        if (tool_ == EditorTool::Move || tool_ == EditorTool::Select) {
            const auto camera = GetViewCamera();
            const auto startRay = MakeViewportRay3D(camera, size(), dragStart_);
            const auto currentRay = MakeViewportRay3D(camera, size(), event->position());
            if (!startRay || !currentRay)
                return;
            LuxEngine::Vec3 movement;
            if (axis_ >= 0) {
                const auto axis = GizmoDirection(initialBasis_, axis_);
                const auto parameter = [&](const ViewportRay3D& ray) -> std::optional<double> {
                    const double parallel = axis.Dot(ray.direction);
                    const double denominator = 1 - parallel * parallel;
                    if (denominator < .0001)
                        return std::nullopt;
                    const auto relative = ray.origin - initialPivot_;
                    return (axis.Dot(relative) - parallel * ray.direction.Dot(relative)) /
                           denominator;
                };
                const auto start = parameter(*startRay), current = parameter(*currentRay);
                if (!start || !current)
                    return;
                double amount = *current - *start;
                movement = axis * double(amount);
            } else {
                auto normal = (camera.GetPosition() - focus_).Normalized();
                if (tool_ == EditorTool::Select) {
                    normal = event->modifiers() & LuxUI::Flags::ShiftModifier
                                 ? LuxEngine::Vec3{0, 0, 1}
                                 : LuxEngine::Vec3{0, 1, 0};
                    if (std::abs(currentRay->direction.Dot(normal)) < .01f ||
                        std::abs(startRay->direction.Dot(normal)) < .01f)
                        normal = (camera.GetPosition() - focus_).Normalized();
                }
                const auto intersect = [&](const ViewportRay3D& ray) {
                    return ray.origin + ray.direction * ((initialPivot_ - ray.origin).Dot(normal) /
                                                         ray.direction.Dot(normal));
                };
                if (std::abs(startRay->direction.Dot(normal)) < .0001f ||
                    std::abs(currentRay->direction.Dot(normal)) < .0001f)
                    return;
                movement = intersect(*currentRay) - intersect(*startRay);
            }
            value.position = initialPosition_ + movement;
            modelingDelta = LuxEngine::Mat4::Translate(movement);
        } else if (tool_ == EditorTool::Rotate) {
            const int axis = axis_ >= 0 ? axis_ : 1;
            double angle = static_cast<double>((drag.x() - drag.y()) * .01);
            const auto camera = GetViewCamera();
            const auto from = MakeViewportRay3D(camera, size(), dragStart_);
            const auto to = MakeViewportRay3D(camera, size(), event->position());
            const auto normal = GizmoDirection(initialBasis_, axis);
            if (from && to && std::abs(from->direction.Dot(normal)) > .001f &&
                std::abs(to->direction.Dot(normal)) > .001f &&
                std::abs((initialPivot_ - from->origin).Dot(normal)) > .001f) {
                const auto direction = [&](const ViewportRay3D& ray) {
                    return (ray.origin +
                            ray.direction * ((initialPivot_ - ray.origin).Dot(normal) /
                                             ray.direction.Dot(normal)) -
                            initialPivot_)
                        .Normalized();
                };
                const auto start = direction(*from), current = direction(*to);
                angle = std::atan2(normal.Dot(start.Cross(current)), start.Dot(current));
            }
            if (event->modifiers() & LuxUI::Flags::ControlModifier)
                angle = std::round(angle / LuxEngine::ToRadians(15)) * LuxEngine::ToRadians(15);
            const auto localRotation = axis == 0   ? LuxEngine::Mat4::RotateX(angle)
                                       : axis == 1 ? LuxEngine::Mat4::RotateY(angle)
                                                   : LuxEngine::Mat4::RotateZ(angle);
            modelingDelta = ModelingAroundPivot(localRotation, initialBasis_, initialPivot_);
            const auto originalRotation = LuxEngine::Mat4::RotateZ(initialRotation_.z) *
                                          LuxEngine::Mat4::RotateY(initialRotation_.y) *
                                          LuxEngine::Mat4::RotateX(initialRotation_.x);
            const auto rotation = document_.GetTransformSpace() == TransformSpace::Local
                                      ? originalRotation * localRotation
                                      : localRotation * originalRotation;
            const auto* m = rotation.elements;
            value.rotation.y = std::asin(std::clamp<double>(-m[2], -1.0f, 1.0f));
            if (std::abs(std::cos(value.rotation.y)) > .00001f) {
                value.rotation.x = std::atan2(m[6], m[10]);
                value.rotation.z = std::atan2(m[1], m[0]);
            } else {
                value.rotation.x = 0;
                value.rotation.z = std::atan2(-m[4], m[5]);
            }
        } else if (tool_ == EditorTool::Scale) {
            double pixels = drag.x() - drag.y();
            if (axis_ >= 0) {
                const auto camera = GetViewCamera();
                const auto direction = GizmoDirection(initialBasis_, axis_);
                const auto projected = ProjectViewportSegment(
                    camera, size(), initialPivot_,
                    initialPivot_ +
                        direction * double(GizmoLength(camera, initialPosition_, height())));
                if (!projected || projected->length() < 1)
                    return;
                pixels = LuxUI::PointF::dotProduct(drag, projected->p2() - projected->p1()) /
                         projected->length();
            }
            const double factor =
                static_cast<double>(std::clamp(std::exp(pixels * .01), .05, 100.0));
            value.scale = {initialScale_.x * (axis_ < 0 || axis_ == 0 ? factor : 1),
                           initialScale_.y * (axis_ < 0 || axis_ == 1 ? factor : 1),
                           initialScale_.z * (axis_ < 0 || axis_ == 2 ? factor : 1)};
            const LuxEngine::Vec3 scale{axis_ < 0 || axis_ == 0 ? factor : 1,
                                        axis_ < 0 || axis_ == 1 ? factor : 1,
                                        axis_ < 0 || axis_ == 2 ? factor : 1};
            modelingDelta =
                ModelingAroundPivot(LuxEngine::Mat4::Scale(scale), initialBasis_, initialPivot_);
        }
        if (std::isfinite(value.position.x) && std::isfinite(value.position.y) &&
            std::isfinite(value.position.z) && std::isfinite(value.rotation.x) &&
            std::isfinite(value.rotation.y) && std::isfinite(value.rotation.z) &&
            std::isfinite(value.scale.x) && std::isfinite(value.scale.y) &&
            std::isfinite(value.scale.z)) {
            if (modelingDrag_) {
                std::string error;
                if (ModelingActive() && PreviewModelingTransform(
                                            modelingInitialMesh_, modelingMesh_, modelingSelection_,
                                            modelingWorld_, modelingDelta, error)) {
                    modelingChanged_ = false;
                    for (size_t index = 0; index < modelingMesh_.vertices.size(); ++index) {
                        const auto delta = modelingMesh_.vertices[index].position -
                                           modelingInitialMesh_.vertices[index].position;
                        if (delta.Dot(delta) > 1e-12f) {
                            modelingChanged_ = true;
                            break;
                        }
                    }
                    PublishModelingPreview();
                }
            } else {
                onTransform_(dragId_, value);
            }
        }
    }
    lastMouse_ = event->position();
}

void SceneViewport3D::wheelEvent(LuxUI::WheelEvent* event) {
    if (orbiting_ && !orbitDrag_ && orbitButton_ == LuxUI::Flags::RightButton) {
        SetMoveSpeed(std::clamp(
            GetEffectiveMoveSpeed() * std::pow(1.2, event->angleDelta().y() / 120.0), .1, 10000.));
        event->accept();
        return;
    }
    if (dragging_ || marquee_)
        CancelInteraction();
    distance_ = std::clamp(distance_ * std::pow(.9, event->angleDelta().y() / 120.0), .1,
                           100000000000000.0);
    update();
}

void SceneViewport3D::RefreshScene() {
    if (modelingDrag_ && !ModelingActive())
        CancelInteraction();
    if (modelingEntity_ && !ModelingActive() && engineRenderer_)
        engineRenderer_->ClearMeshPreview();
    update();
}

void SceneViewport3D::SetTool(EditorTool tool) {
    if (tool_ != tool)
        CancelInteraction();
    tool_ = tool;
}
} // namespace LuxEditor

namespace LuxEditor {
LuxEngine::PerspectiveCamera SceneViewport3D::GetViewCamera() const {
    auto camera = MakeViewportCamera3D(size(), focus_, yaw_, pitch_, distance_);
    double fov, nearClip, farClip;
    GetViewProjection(fov, nearClip, farClip);
    camera.SetPerspective(LuxEngine::ToRadians(fov),
                          static_cast<double>(std::max(1, width())) / std::max(1, height()),
                          nearClip, farClip);
    if (roll_ != 0) {
        const auto& view = camera.GetViewMatrix().elements;
        const LuxEngine::Vec3 right{view[0], view[4], view[8]};
        const LuxEngine::Vec3 up{view[1], view[5], view[9]};
        camera.SetUp(up * static_cast<double>(std::cos(roll_)) +
                     right * static_cast<double>(std::sin(roll_)));
    }
    return camera;
}

void SceneViewport3D::UseEditorProjection() {
    roll_ = 0;
    viewFovDegrees_ = 60;
    viewNearClip_ = viewFarClip_ = 0;
}

void SceneViewport3D::GetViewProjection(double& fovDegrees, double& nearClip,
                                        double& farClip) const {
    fovDegrees = viewFovDegrees_;
    nearClip = viewNearClip_ > 0 ? viewNearClip_
                                 : static_cast<double>(std::clamp(distance_ * .001, .001, 1000.));
    farClip = viewFarClip_ > nearClip ? viewFarClip_
                                      : static_cast<double>(std::max(1000000., distance_ * 1000.));
}

bool SceneViewport3D::SetViewCamera(const LuxEngine::PerspectiveCamera& camera, double fovDegrees,
                                    double nearClip, double farClip) {
    const auto position = camera.GetPosition();
    const auto direction = camera.GetTarget() - position;
    const double length = std::hypot(direction.x, direction.y, direction.z);
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
        !std::isfinite(length) || length < 1e-7 || !std::isfinite(fovDegrees) || fovDegrees <= 0 ||
        fovDegrees >= 180 || !std::isfinite(nearClip) || nearClip <= 0 || !std::isfinite(farClip) ||
        farClip <= nearClip)
        return false;
    const auto& view = camera.GetViewMatrix().elements;
    const LuxEngine::Vec3 desiredUp{view[1], view[5], view[9]};
    if (!std::isfinite(desiredUp.x) || !std::isfinite(desiredUp.y) || !std::isfinite(desiredUp.z))
        return false;
    try {
        (void)LuxEngine::Mat4::Perspective(
            LuxEngine::ToRadians(fovDegrees),
            static_cast<double>(std::max(1, width())) / std::max(1, height()), nearClip, farClip);
    } catch (const std::exception&) {
        return false;
    }
    CancelInteraction();
    const auto forward = direction * static_cast<double>(1 / length);
    distance_ = std::clamp(length, .1, 100000000000000.);
    focus_ = position + forward * static_cast<double>(distance_);
    yaw_ = std::atan2(-forward.x, -forward.z);
    pitch_ = std::asin(std::clamp(static_cast<double>(forward.y), -1., 1.));
    viewFovDegrees_ = fovDegrees;
    viewNearClip_ = nearClip;
    viewFarClip_ = farClip;
    roll_ = 0;
    const auto unrolled = GetViewCamera();
    const auto& basis = unrolled.GetViewMatrix().elements;
    const LuxEngine::Vec3 right{basis[0], basis[4], basis[8]};
    const LuxEngine::Vec3 up{basis[1], basis[5], basis[9]};
    roll_ = std::atan2(desiredUp.Dot(right), desiredUp.Dot(up));
    preset_ = ViewPreset::Perspective;
    update();
    return true;
}

std::shared_ptr<EngineSceneRenderer> SceneViewport3D::GetRenderer() const {
    return engineRenderer_;
}

bool SceneViewport3D::SetMoveSpeed(double unitsPerSecond) {
    if (!std::isfinite(unitsPerSecond) || unitsPerSecond < 0 || unitsPerSecond > 10000)
        return false;
    if (moveSpeed_ == unitsPerSecond)
        return true;
    moveSpeed_ = unitsPerSecond;
    if (onMoveSpeedChanged_)
        onMoveSpeedChanged_(moveSpeed_);
    return true;
}

double SceneViewport3D::GetMoveSpeed() const {
    return moveSpeed_;
}

double SceneViewport3D::GetEffectiveMoveSpeed() const {
    return moveSpeed_ > 0 ? moveSpeed_ : std::max(2., distance_ * .5);
}

void SceneViewport3D::SetMoveSpeedChangedCallback(std::function<void(double)> callback) {
    onMoveSpeedChanged_ = std::move(callback);
}

void SceneViewport3D::SetNavigationMessageCallback(
    std::function<void(const LuxUI::String&)> callback) {
    onNavigationMessage_ = std::move(callback);
}

void SceneViewport3D::keyReleaseEvent(LuxUI::KeyEvent* event) {
    flyKeys_.erase(event->key());
    if (event->key() == LuxUI::Flags::Key_Shift)
        flyFast_ = false;
    LuxUI::Widget::keyReleaseEvent(event);
}

void SceneViewport3D::RotateView(LuxUI::PointF delta) {
    if (!std::isfinite(delta.x()) || !std::isfinite(delta.y()))
        return;
    const auto eye = GetViewCamera().GetPosition();
    // OS pointer speed and acceleration are already included in logical position().
    // Convert through the vertical FOV without reapplying a device-pixel ratio.
    const double halfFovTangent = std::tan(LuxEngine::ToRadians(viewFovDegrees_) * .5);
    const double viewportHeight = std::max(1, height());
    const double yawDelta = 2 * std::atan(delta.x() * halfFovTangent / viewportHeight);
    const double pitchDelta = 2 * std::atan(delta.y() * halfFovTangent / viewportHeight);
    const bool orbit = orbitDrag_;
    yaw_ = std::remainder(yaw_ + (orbit ? yawDelta : -yawDelta), 2 * std::numbers::pi);
    pitch_ = std::clamp(pitch_ + (orbit ? pitchDelta : -pitchDelta), -1.55, 1.55);
    if (!orbit)
        focus_ += eye - GetViewCamera().GetPosition();
    preset_ = ViewPreset::Perspective;
    update();
}

void SceneViewport3D::ReportPointerLimitation() {
    if (pointerCapture_.GetMode() != LuxUI::PointerCaptureMode::Limited || pointerLimitationShown_)
        return;
    pointerLimitationShown_ = true;
    setToolTip(pointerCapture_.GetLimitation());
    if (onNavigationMessage_)
        onNavigationMessage_(pointerCapture_.GetLimitation());
}

void SceneViewport3D::AdvanceFlyCamera() {
    const auto now = std::chrono::steady_clock::now();
    const auto dt = std::clamp(std::chrono::duration<double>(now - cameraTick_).count(), 0., .05);
    cameraTick_ = now;
    if (!isVisible())
        return;
    if (!orbiting_ || orbitDrag_ || !hasFocus() || flyKeys_.empty()) {
        if (engineFrame_ && (engineRenderer_->HasPendingMaterialTextures() ||
                             !document_.GetScene().GetSettings().renderLayer.empty()))
            update();
        return;
    }
    const auto camera = GetViewCamera();
    const auto forward = (camera.GetTarget() - camera.GetPosition()).Normalized();
    const auto right = forward.Cross({0, 1, 0}).Normalized();
    LuxEngine::Vec3 direction;
    if (flyKeys_.contains('W'))
        direction += forward;
    if (flyKeys_.contains('S'))
        direction += forward * -1;
    if (flyKeys_.contains('D'))
        direction += right;
    if (flyKeys_.contains('A'))
        direction += right * -1;
    if (flyKeys_.contains('E'))
        direction.y += 1;
    if (flyKeys_.contains('Q'))
        direction.y -= 1;
    const bool shift =
        flyFast_ || (LuxUI::Application::keyboardModifiers() & LuxUI::Flags::ShiftModifier);
    focus_ += direction.Normalized() *
              static_cast<double>(dt * GetEffectiveMoveSpeed() * (shift ? 3 : 1));
    update();
}
} // namespace LuxEditor
