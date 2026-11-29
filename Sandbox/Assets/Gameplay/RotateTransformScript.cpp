HEADER_BEGIN
#include "H_Script.h"

class RotateTransformScript
{
public:
    void OnStart(EntityHandle self);
    void Update(EntityHandle);

private:
    inline static const Quaternion ROTATION_PER_UPDATE = Quaternion::EulerToQuat({ 0.05f, 0.0f, 0.08f });
    Transform m_transform;
    float time = 0.0f;
};
HEADER_END

SOURCE_BEGIN

void RotateTransformScript::OnStart(EntityHandle self)
{
    // Facadeを保持して毎フレームの解決を省く
    m_transform = World::GetProcess<Transform>(self);
}

void RotateTransformScript::Update(EntityHandle)
{
    m_transform.SetLocalRotation(ROTATION_PER_UPDATE * m_transform.GetLocalRotation());
}

SOURCE_END
