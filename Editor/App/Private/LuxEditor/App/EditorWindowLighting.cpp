#include <LuxEditor/App/EditorWindow.hpp>
#include <LuxEngine/Scene/Entity.hpp>
#include <LuxUI/Widgets.hpp>
#include <limits>

namespace LuxEditor {
void EditorWindow::AddPointLightEntity() {
    RecordEdit(LUX_UI_TEXT("점광원 추가"), [this] {
        auto entity = document_.CreateEntity("점광원");
        entity.GetComponent<LuxEngine::TransformComponent>().position = {0, 2, 0};
        entity.AddComponent<LuxEngine::PointLightComponent>();
    });
    SetWorkspace(false);
    viewportTabs_->setCurrentIndex(0);
    RefreshAll();
}

void EditorWindow::BuildPointLightDetails(LuxUI::VBoxLayout* layout) {
    auto* group = new LuxUI::GroupBox(LUX_UI_TEXT("점광원"), inspectorBody_);
    auto* form = new LuxUI::FormLayout(group);
    form->setRowWrapPolicy(LuxUI::FormLayout::WrapLongRows);
    const auto toggle = [&](const LuxUI::String& label, const LuxUI::String& name) {
        auto* field = new LuxUI::CheckBox(label, group);
        field->setObjectName(name);
        form->addRow(field);
        connect(field, &LuxUI::CheckBox::toggled, this,
                [this, field] { OnPointLightChanged(field); });
        return field;
    };
    const auto number = [&](const LuxUI::String& label, const LuxUI::String& name, double min,
                            double max, double step) {
        auto* field = new LuxUI::DoubleSpinBox(group);
        field->setObjectName(name);
        field->setDecimals(5);
        field->setRange(min, max);
        field->setSingleStep(step);
        field->setKeyboardTracking(false);
        form->addRow(label, field);
        connect(field, qOverload<double>(&LuxUI::DoubleSpinBox::valueChanged), this,
                [this, field] { OnPointLightChanged(field); });
        return field;
    };
    pointLightEnabled_ = toggle(LUX_UI_TEXT("조명 켜기"), LUX_UI_TEXT("pointLightEnabled"));
    pointLightColor_[0] =
        number(LUX_UI_TEXT("빨강 R"), LUX_UI_TEXT("pointLightRed"), 0, 65504, .05);
    pointLightColor_[1] =
        number(LUX_UI_TEXT("초록 G"), LUX_UI_TEXT("pointLightGreen"), 0, 65504, .05);
    pointLightColor_[2] =
        number(LUX_UI_TEXT("파랑 B"), LUX_UI_TEXT("pointLightBlue"), 0, 65504, .05);
    pointLightIntensity_ =
        number(LUX_UI_TEXT("강도"), LUX_UI_TEXT("pointLightIntensity"), 0, 10000, .5);
    pointLightRadius_ = number(LUX_UI_TEXT("반경 (m)"), LUX_UI_TEXT("pointLightRadius"), .00001,
                               std::numeric_limits<float>::max(), .5);
    pointLightShadow_ =
        toggle(LUX_UI_TEXT("레이 트레이싱 그림자"), LUX_UI_TEXT("pointLightShadow"));
    auto* remove = new LuxUI::PushButton(LUX_UI_TEXT("점광원 제거"), group);
    remove->setObjectName(LUX_UI_TEXT("removePointLight"));
    connect(remove, &LuxUI::PushButton::clicked, this, [this] { SetPointLightAttached(false); });
    form->addRow(remove);
    layout->addWidget(group);
}

void EditorWindow::RefreshPointLightDetails() {
    const auto selected = document_.GetSelected();
    const auto* light =
        selected ? selected.TryGetComponent<LuxEngine::PointLightComponent>() : nullptr;
    if (!light)
        return;
    pointLightEnabled_->setChecked(light->enabled);
    pointLightShadow_->setChecked(light->castsShadow);
    pointLightIntensity_->setValue(light->intensity);
    pointLightRadius_->setValue(light->radius);
    pointLightColor_[0]->setValue(light->color.x);
    pointLightColor_[1]->setValue(light->color.y);
    pointLightColor_[2]->setValue(light->color.z);
}

void EditorWindow::SetPointLightAttached(bool attached) {
    auto selected = document_.GetSelected();
    if (!selected || selected.HasComponent<LuxEngine::PointLightComponent>() == attached)
        return;
    RecordEdit(attached ? LUX_UI_TEXT("점광원 추가") : LUX_UI_TEXT("점광원 제거"),
               [this, attached] {
                   auto entity = document_.GetSelected();
                   if (attached) {
                       if (!entity.HasComponent<LuxEngine::TransformComponent>())
                           entity.AddComponent<LuxEngine::TransformComponent>();
                       entity.AddComponent<LuxEngine::PointLightComponent>();
                   } else
                       entity.RemoveComponent<LuxEngine::PointLightComponent>();
                   document_.MarkDirty();
               });
    RefreshAll();
}

void EditorWindow::OnPointLightChanged(const LuxUI::Widget* field) {
    if (refreshingInspector_ || !document_.GetSelected())
        return;
    auto* current = document_.GetSelected().TryGetComponent<LuxEngine::PointLightComponent>();
    if (!current)
        return;
    auto light = *current;
    if (field == pointLightEnabled_)
        light.enabled = pointLightEnabled_->isChecked();
    else if (field == pointLightShadow_)
        light.castsShadow = pointLightShadow_->isChecked();
    else if (field == pointLightIntensity_)
        light.intensity = static_cast<float>(pointLightIntensity_->value());
    else if (field == pointLightRadius_)
        light.radius = static_cast<float>(pointLightRadius_->value());
    else if (field == pointLightColor_[0])
        light.color.x = pointLightColor_[0]->value();
    else if (field == pointLightColor_[1])
        light.color.y = pointLightColor_[1]->value();
    else if (field == pointLightColor_[2])
        light.color.z = pointLightColor_[2]->value();
    if (light == *current)
        return;
    RecordEdit(LUX_UI_TEXT("점광원 속성 변경"), [this, light] {
        document_.GetSelected().GetComponent<LuxEngine::PointLightComponent>() = light;
        document_.MarkDirty();
    });
    RefreshAll();
}
} // namespace LuxEditor
