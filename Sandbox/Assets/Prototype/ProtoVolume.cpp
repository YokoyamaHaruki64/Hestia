HEADER_BEGIN
#include "H_Script.h"

// Script から Volume を動かせることの確認用。欄の値を毎フレーム Volume へ写す
class ProtoVolume
{
public:
    void Update(EntityHandle self);

private:
    SERIALIZE() bool m_ssr = true;
    SERIALIZE() bool m_ssgi = true;
    SERIALIZE() bool m_bloom = true;
    SERIALIZE() float m_bloomIntensity = 0.2f;
    SERIALIZE() float m_exposure = 0.0f;
    SERIALIZE() float m_ambientScale = 1.0f;
};
HEADER_END

SOURCE_BEGIN
void ProtoVolume::Update(EntityHandle self)
{
    auto volume = World::GetProcess<Volume>(self);
    const float ambient = 0.08f * m_ambientScale;
    if (!volume.SetEffectEnabled("SSR", m_ssr) || !volume.SetEffectEnabled("SSGI", m_ssgi) ||
        !volume.SetEffectEnabled("Bloom", m_bloom) ||
        !volume.SetFloat("Bloom", "_Intensity", m_bloomIntensity) || !volume.SetExposure(m_exposure) ||
        !volume.SetAmbient({ { ambient, ambient, ambient, 1.0f }, 0.0f }))
        Logger::Error("ProtoVolume: could not update the Volume");
}
SOURCE_END
