# 最低デバイス要件

描画アーキテクチャ（レンダースレッド分離・Bindless・SoAカリング等）の前提となるHestiaの最低動作環境・デバイス要件を定める。

## OS

- Windows 10（64-bit、バージョン20H1 / Build 19041以降）またはWindows 11（64-bit）

## GPU / Direct3D 12

| 項目 | 最低要件 | 目的・根拠 |
| --- | --- | --- |
| Feature Level | `D3D_FEATURE_LEVEL_12_0` | モダンDX12機能およびShader Model 6.6の前提 |
| Shader Model | `D3D_SHADER_MODEL_6_6` | `ResourceDescriptorHeap`によるDynamic Resources（Bindless）を前提とする |
| Resource Binding Tier | `D3D12_RESOURCE_BINDING_TIER_3` | 単一Descriptor Heapによる大規模／Bindlessバインド |

- **目安となる対応GPU世代**：NVIDIA GeForce GTX 900 / 10系以降、AMD Radeon RX 400 / 500系以降、Intel Iris Xe（第11世代Core）/ Arc以降。
- **DirectX 12 Agility SDK**：OSバージョン差を吸収してShader Model 6.6を安定動作させるため、配布バイナリへのAgility SDK同梱を前提とする（導入は要件検査またはBindless実装フェーズで行う）。
- **起動時検証**：`DX12Device::CreateDevice`で`CheckFeatureSupport`を用いて上記要件を確認し、満たさないアダプタを除外・エラー報告する。
- **ソフトウェアアダプタ（WARP）**：自動テストおよびヘッドレス検証用として、ハードウェアアダプタが利用できない場合のWARPフォールバックを維持する。

## CPU / SIMD

- **アーキテクチャ**：x64、論理4スレッド以上（メインスレッド・レンダースレッド・将来の並列処理を前提とする）。
- **SIMD命令セット**：最低要件は**SSE4.2**（現行の`H_SIMDMath`実装を基準とする）。将来SoAフラスタムカリング等で8要素幅の処理が必要になった場合は、AVX2必須への引き上げまたは実行時分岐を別途検討する。

## 関連リンク

- [全体設計](../Architecture.md)
- [レンダースレッドの設計](Graphics/RenderThread.md)
- [未決事項](../OpenDecisions.md)
- [DX12Device](../../Engine/Source/Graphics/DX12Device.cpp)
- [H_SIMDMath](../../Utility/Include/Math/H_SIMDMath.h)
