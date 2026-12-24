HEADER_BEGIN
#include "H_Script.h"

// 映り込みと残像を確かめるため、左右に往復させる
class ProtoMover
{
public:
    void OnStart(EntityHandle self);
    void Update(EntityHandle self);

private:
    SERIALIZE() float m_range = 3.0f;       // 中心から左右へ動く幅
    SERIALIZE() float m_speed = 2.0f;       // 0 なら右端で止める
    Vector3 m_center;
    float m_time = 0.0f;
};
HEADER_END

SOURCE_BEGIN
#include <cmath>

void ProtoMover::OnStart(EntityHandle self)
{
    m_center = World::GetProcess<Transform>(self).GetLocalPosition();
}

void ProtoMover::Update(EntityHandle self)
{
    m_time += Time::DeltaTime() * m_speed;
    const float offset = m_speed > 0.0f ? std::sin(m_time) : 1.0f;
    World::GetProcess<Transform>(self).SetLocalPosition({ m_center.x + offset * m_range, m_center.y, m_center.z });
}
SOURCE_END
