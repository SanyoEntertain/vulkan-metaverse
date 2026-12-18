# Vulkan에서 Polygon 렌더링과 메시 기반 Gaussian Splatting 비교

[![Sponza 전경에서 소품 96개에 Gaussian Splatting을 적용한 결과](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/courtyard.png)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/comparison.mp4)

*그림 1. 주간 조명에서 렌더링한 Sponza 전경(영상 1.5초). 건물과 식생 등 배경은 Polygon으로 유지하고 소품 96개에 Gaussian Splatting을 적용했다.*

[비교 영상 보기 (MP4, 12초)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/comparison.mp4) | [소품 6종 근접 비교 (MP4, 36초)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/closeups.mp4) | [GIF 미리보기](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/preview.gif) | [원본 이미지](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/courtyard.png)

## 1. 서론

### 연구 배경과 목적

3D Gaussian Splatting(3DGS)은 여러 시점에서 촬영한 사진을 바탕으로 3D 장면을 복원하고 새로운 시점의 영상을 합성한다. 본 연구는 다음 질문에서 출발했다. 기존에 Polygon 방식으로 렌더링하던 High-poly 모델의 표면에 Gaussian을 직접 배치하면, 원본의 디테일을 유지하면서 렌더링 비용을 줄일 수 있을까?

이를 확인하기 위해 동일한 오브젝트에 Polygon 렌더링과 Gaussian Splatting을 각각 적용하고 같은 카메라 움직임과 조명 조건에서 결과를 비교했다. 화질과 GPU 시간, 메모리 사용량을 기준으로 어떤 조건에서 Gaussian Splatting을 활용할 수 있는지 평가했다.

## 2. 관련 연구

### 영상 기반 3D 복원

Kerbl 등(2023)은 [3D Gaussian Splatting for Real-Time Radiance Field Rendering](https://repo-sam.inria.fr/fungraph/3d-gaussian-splatting/)에서 여러 시점의 사진으로부터 얻은 희소 점군을 초기값으로 사용했다. 각 Gaussian의 위치와 공분산을 최적화하고 공간 밀도를 조절해 새로운 시점의 영상을 실시간으로 합성했다.

Huang 등(2024)은 [2D Gaussian Splatting for Geometrically Accurate Radiance Fields](https://surfsplatting.github.io/)에서 방향성을 갖는 평면 디스크로 물체의 표면을 표현했다. 광선과 디스크의 교차점을 기준으로 깊이를 계산해 얇은 표면의 형상이 시점에 따라 달라지는 문제를 줄였다.

### 메시와 Gaussian의 결합

Guédon과 Lepetit(2024)은 [SuGaR: Surface-Aligned Gaussian Splatting for Efficient 3D Mesh Reconstruction and High-Quality Mesh Rendering](https://anttwo.github.io/sugar/)에서 Gaussian을 물체 표면에 정렬한 뒤 메시를 복원했다. 추가 최적화 단계에서는 복원된 삼각형에 Gaussian을 결합해 메시를 편집할 때 Gaussian도 함께 변형되도록 했다.

## 3. 방법론

### 3.1 시스템 파이프라인

Polygon 렌더링과 Gaussian Splatting에 각각 별도의 Vulkan 그래픽스 파이프라인과 Vertex Shader, Fragment Shader를 구성했다. Polygon 렌더링에서는 원본 삼각형을 래스터화하고, Gaussian Splatting에서는 삼각형을 분할해 생성한 타원형 splat을 화면에 투영한 뒤 깊이 검사와 가중치 누적을 거쳐 색상을 계산한다.

두 방식은 동일한 PBR(Physically Based Rendering) 계산 코드와 재질 데이터를 공유한다. 렌더링 결과를 같은 depth buffer를 기준으로 합성한 뒤 Indirect Lighting을 반영하고, Tone Mapping과 FXAA 등의 Post-processing을 적용해 최종 영상을 출력하게 된다.

![glTF 장면 합성부터 모델별 렌더링 방식 선택과 최종 출력까지의 구조](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/pipeline.png)

*그림 2. glTF 입력부터 모델별 렌더링 방식 선택, 조명 합성 및 화면 출력까지의 처리 과정.*

### 3.2 모델 배치와 splat 생성

**모델 배치.** 노드 계층을 따라 누적한 변환을 $N$, 모델의 bounding box 하단 중심을 $b$라 할 때, 목표 위치 $t$에 배치한 정점 $p$의 클립 좌표는 다음과 같다.

$$
p_{\mathrm{clip}} = P\,V\,T(t)\,R_y(\theta)\,S(s)\,T(-b)\,N\,p
$$

하단 중심을 기준으로 배율 $s$와 Y축 회전각 $\theta$를 적용해 크기나 방향이 달라져도 바닥에 닿는 위치를 유지했으며, 같은 모델을 여러 곳에 배치할 때는 메시와 재질을 공유하고 변환 행렬과 bounding box만 개별적으로 관리했다.

**삼각형 분할.** 각 프리미티브의 삼각형 수 $F$를 기준으로 LOD별 목표 splat 수 $B$를 정했다. 면적이 $A$인 삼각형의 각 변을 $n$등분하면 같은 면적의 삼각형 셀 $n \times n$개가 생성된다.

$$
B = \operatorname{clamp}\!\left(96\sqrt{F},\,2048,\,65536\right)
$$

$$
n = \left\lfloor \operatorname{clamp}\!\left(\sqrt{\frac{B A}{\sum_j A_j}},\,1,\,255\right) \right\rfloor
$$

![삼각형 분할과 타원형 splat 배치](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/sampling.png)

*그림 3. 삼각형의 각 변을 3등분해 생성한 9개 셀과 셀별 Gaussian 가중치 분포. 색이 진할수록 가중치가 크다.*

Medium 및 Low LOD에서는 $B$를 각각 High LOD 설정의 1/4과 1/16로 줄였다. 작은 잎이나 얇은 주름도 유지할 수 있도록 면적이 양수인 모든 삼각형에 최소 한 개의 splat을 할당하므로 실제 생성 개수는 $B$를 초과할 수 있다.

### 3.3 깊이 검사와 조명 합성

각 splat은 정점 인덱스 세 개, 셀 좌표, 분할 수, 셀 방향을 포함해 16바이트로 구성된다. GPU는 셀 중심을 기준으로 사각형을 구성하고, 원본 삼각형의 무게중심 좌표를 이용해 위치, 법선, 접선 및 재질별 UV를 보간한다.

Opaque 표면은 먼저 픽셀별로 가장 가까운 깊이를 기록한다. 이후 원본 삼각형 내부에서 normalized radius $r \leq 1$ 조건을 만족하고 깊이 검사를 통과한 프래그먼트에 다음 가중치를 적용해 Direct Lighting과 Indirect Lighting을 채널별로 합성한다.

$$
w = \exp\!\left(-4.5\,r^2\right)
$$

$$
C = \frac{\sum_i w_i C_i}{\sum_i w_i}
$$

가중합을 정규화한 뒤 동일한 depth buffer에 Polygon을 그린다. 반투명 재질은 인접한 splat이 겹쳐 불투명도가 높아지지 않도록 각 셀의 경계에서 잘라 별도로 합성하며, 두 방식 모두 원본 메시로 그림자를 계산한다.

Indirect Lighting과 반사는 12 × 8 × 12 격자에 배치한 조명 프로브마다 128개 방향으로 광선을 추적해 미리 계산했다. 렌더링 시 주변 프로브 8개의 값을 보간하고, 가로와 세로 해상도를 각각 절반으로 줄인 화면에서 픽셀당 16개 지점을 샘플링해 Screen Space Global Illumination(SSGI)을 추가했다.

## 4. 실험 및 결과

### 4.1 실험 설정

Intel Sponza의 건물, 커튼, 담쟁이, Cypress 두 그루를 배경으로 Poly Haven 모델 12종을 종류별로 6개 또는 10개씩 총 96개 배치했다. 고유 프리미티브 498개와 텍스처 138개를 사용했으며, 모델별 검사에서 12종 모두 드로 콜 수가 예상값과 일치하고 화면에 splat이 표시되는 것을 확인했다.

**실행 환경.** Fedora Linux 44에서 Ryzen 5 5600과 GeForce RTX 4060을 사용했다. NVIDIA 드라이버 620.85.02와 Vulkan 1.4.357을 적용한 Release 빌드에서 해상도 1280 × 720, 주간 조명, High LOD, splat 배율 1로 고정하고 프로브 기반 Indirect Lighting과 반사, SSGI를 활성화했다.

**측정 방법.** 전체 장면에서는 소품 96개를 배치한 공간을 좌우로 둘러보고, 근접 장면에서는 카메라 모델 10개만 남긴 뒤 그중 한 대를 중심으로 거리를 바꾸며 한 바퀴 회전했다. 각 경로에서 배경만 표시하는 조건과 소품을 Polygon 또는 Gaussian으로 렌더링하는 조건을 세 차례씩 비교하되, 매회 실행 순서를 바꿨다.

매회 180프레임 중 처음 15프레임과 마지막 프레임을 제외해 조건별 492프레임, 총 2,952프레임을 분석했다. 영상 저장에 소요되는 시간이 성능 측정에 포함되지 않도록 동일한 경로를 별도로 재생해 캡처했다.

### 4.2 정량 평가

| 장면 | 렌더링 방식 | 프레임 시간(ms) | GPU 중앙값(ms) | GPU p95(ms) | FPS | 할당량(MiB) |
|---|---|---:|---:|---:|---:|---:|
| 전체 | 배경 | 16.67 | 8.27 | 8.53 | 60.0 | 2,213.08 |
| 전체 | Polygon | 16.67 | 12.09 | 12.62 | 60.0 | 2,213.08 |
| 전체 | Gaussian | 21.47 | 21.03 | 22.20 | 46.6 | 2,309.29 |
| 근접 | 배경 | 16.67 | 4.34 | 5.45 | 60.0 | 2,213.08 |
| 근접 | Polygon | 16.67 | 4.47 | 5.65 | 60.0 | 2,213.08 |
| 근접 | Gaussian | 16.67 | 4.99 | 6.30 | 60.0 | 2,244.49 |

*표 1. 장면별 렌더링 성능과 메모리 할당량. FPS는 FIFO 표시 대기를 포함한 프레임 시간 중앙값을 기준으로 산출했으며, 할당량은 렌더러가 유지하는 Vulkan 버퍼와 이미지의 합계다.*

![장면별 GPU 시간 중앙값](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/timing.png)

*그림 4. 전체 장면과 근접 장면에서 측정한 렌더링 방식별 GPU 시간 중앙값.*

전체 장면에서 GPU 시간은 Polygon 12.09 ms, Gaussian 21.03 ms로 측정되었다. Gaussian의 깊이 검사와 가중치 누적, 정규화에 8.71 ms가 소요되어 전체 증가분 8.94 ms(73.9%)의 대부분을 차지했다. 메모리 할당량은 원본 메시 외에 splat 버퍼 66.20 MiB와 렌더 타깃 30.00 MiB가 추가되면서 약 96.21 MiB 증가했다.

근접 장면에서는 Gaussian 적용 시 GPU 시간이 4.47 ms에서 4.99 ms로 0.52 ms 증가했으나, 두 방식 모두 화면 표시 주기 내에 렌더링을 마쳐 약 60 FPS를 유지했다.

### 4.3 영상 비교와 국소 오차

[![전체 장면과 근접 장면의 좌우 비교 GIF](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/preview.gif)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/comparison.mp4)

[![Sponza 전경과 카메라 근접 장면의 Polygon 및 Gaussian 비교](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/frames.png)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/comparison.mp4)

*그림 5. Polygon(왼쪽)과 Gaussian(오른쪽)의 렌더링 결과. 위는 Sponza 전경(3초), 아래는 카메라 모델의 근접 장면(6초)이다. [스틸 컷](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/frames.png) / [전체 영상](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/comparison.mp4)*

**0~6초, Sponza 전경.** 시점을 좌우로 이동할 때 기둥과 커튼이 겹치는 순서와 금속 잔, 조각상의 위치는 두 방식에서 일치했으며, 차이는 화면 하단의 잎과 금속 장식 경계에 집중되었다.

**6~12초, 카메라 모델 근접 장면.** 렌즈 테두리와 바닥에 놓인 스트랩의 곡선은 두 영상에서 거의 일치했다. 8초 부근에는 기둥과 커튼이 시야를 가렸다가 회전이 이어지면서 카메라 뒷면이 나타난다.

| 장면 | RGB MAE | PSNR (dB) | 휘도 SSIM | 시간차 MAE |
|---|---:|---:|---:|---:|
| 전체 | 0.0582 | 49.19 | 0.99909 | 0.1117 |
| 근접 | 0.0499 | 48.23 | 0.99936 | 0.0871 |

*표 2. 각 경로에서 인코딩 전 동일 시점의 8비트 RGB 영상 180쌍을 비교한 결과. PSNR은 전체 평균제곱오차, SSIM은 8 × 8 휘도 블록, 시간차 MAE는 연속된 179개 구간의 프레임 변화량을 기준으로 산출했다.*

두 방식의 렌더링 결과는 화면을 나란히 놓고 보아도 시각적으로 거의 차이가 없었다. 전체 장면과 근접 장면의 SSIM은 각각 0.99909와 0.99936으로, 카메라가 움직이는 동안에도 금속 잔의 윤곽과 렌즈의 반사, 스트랩의 곡선이 유사하게 유지되었다.

### 4.4 소품별 근접 비교

공통 배경의 영향을 줄이기 위해 카메라, 황동 잔, 격자 상자, 라운지체어, 조각상, 공구 카트를 각각 세 시점에서 확대 촬영했다. 표 1의 성능 실험과 별도로 각 시점에서 동일한 구도로 두 장의 1600 × 1200 이미지를 렌더링했다. 주간 조명과 High LOD는 그대로 유지했다.

![카메라 렌즈, 상자 격자, 조각상의 확대 비교와 색상으로 표시한 픽셀 오차](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/detail.png)

*그림 6. 위에서부터 카메라 렌즈, 상자의 격자, 조각상의 금속 장식을 320 × 200픽셀씩 잘라 2배로 확대했다. 왼쪽은 Polygon, 가운데는 Gaussian, 오른쪽은 픽셀별 RGB 평균절대오차다. 8비트 색상 값의 차이가 0이면 남색, 8 이상이면 주황색으로 표시했다.*

렌즈의 작은 글자와 격자 사이로 보이는 배경까지 두 영상에서 비슷하게 표현되었다. 반면 오차 지도에서는 렌즈의 금속 테두리, 상자의 격자가 교차하는 지점, 조각상의 반사광을 따라 차이가 드러났다. 그림 6의 각 영역에서 측정한 RGB MAE는 위에서부터 0.89, 0.68, 1.05였다.

렌더러의 커버리지 마스크에서 Gaussian이 표시된 픽셀만 추출해 Polygon 영상의 같은 위치와 RGB 값을 비교했다. 18개 시점의 소품 영역 MAE는 최소 0.24, 최대 0.91이었으며, 시점별 MAE의 평균은 0.68이었다. 공통 배경을 제외한 뒤에도 두 영상의 평균 차이는 8비트 색상 값 한 단계 미만이었다.

[소품 6종 비교 영상 (36초)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/closeups.mp4) | [시점별 촬영 조건과 오차 측정값](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/data/views.csv)

**그림 7. 소품별 세 시점 비교**

각 이미지에서 왼쪽은 Polygon, 오른쪽은 Gaussian이다. 위에서부터 시점 1, 2, 3의 순서로 배치했으며 AZ는 방위각, EL은 고도각이다. 각 그림 아래의 소품 영역 MAE도 같은 순서로 표기했다. 이미지를 선택하면 3200 × 3960픽셀의 무손실 원본을 확인할 수 있다.

**7(a) 카메라 (0~6초)**

[![카메라의 세 시점 비교](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/camera.webp)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/camera.webp)

*렌즈 테두리와 스트랩의 곡선, 뒷면의 금속 장식 (MAE 0.70, 0.85, 0.61).*

**7(b) 황동 잔 (6~12초)**

[![황동 잔의 세 시점 비교](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/brass.webp)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/brass.webp)

*잔의 얇은 테두리와 곡면을 따라 이동하는 반사광 (MAE 0.68, 0.80, 0.63).*

**7(c) 격자 상자 (12~18초)**

[![격자 상자의 세 시점 비교](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/crate.webp)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/crate.webp)

*교차하는 격자와 구멍 사이로 보이는 배경 (MAE 0.91, 0.69, 0.68).*

**7(d) 라운지체어 (18~24초)**

[![라운지체어의 세 시점 비교](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/chair.webp)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/chair.webp)

*가죽 주름과 팔걸이의 곡선, 등받이 뒷면의 나뭇결 (MAE 0.44, 0.45, 0.24).*

**7(e) 조각상 (24~30초)**

[![조각상의 세 시점 비교](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/statue.webp)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/statue.webp)

*금속 표면의 반사광과 옷자락의 주름 (MAE 0.61, 0.84, 0.58).*

**7(f) 공구 카트 (30~36초)**

[![공구 카트의 세 시점 비교](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/cart.webp)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/views/cart.webp)

*서랍 손잡이와 가는 프레임, 바퀴의 윤곽 (MAE 0.67, 0.91, 0.89).*

## 5. 결론 및 향후 과제

### 연구 결과

기존 glTF 메시의 재질과 조명을 유지하면서 모델 종류별로 Polygon 렌더링과 Gaussian Splatting을 선택할 수 있는 시스템을 구현했다. 소품 96개에 Gaussian을 적용한 결과, Polygon 영상과의 구조적 유사도(SSIM)는 0.99909였다. 소품 6종을 세 시점씩 확대한 비교에서도 두 방식은 시각적으로 거의 구별되지 않았다. 원본의 디테일을 유지하는 데는 성공했지만, 전체 장면의 GPU 시간은 73.9% 증가했고 표시 속도는 60.0 FPS에서 46.6 FPS로 감소했다.

카메라 모델만 전환한 근접 장면에서는 두 방식 모두 약 60 FPS를 유지했다. 이 결과를 바탕으로 소품이 밀집한 장면에서는 GPU 비용이 큰 모델을 Polygon으로 유지하고 관찰 대상에 선택적으로 Gaussian을 적용하는 방식을 제안한다.

### 한계 및 개선 방향

**Gaussian 개수 최적화.** 현재 구현은 면적이 양수인 삼각형마다 최소 한 개의 splat을 생성한다. 따라서 작은 삼각형이 많은 High-poly 모델에서는 LOD를 낮춰도 처리해야 할 splat 수가 크게 줄지 않을 수 있다. 향후에는 재질이 같고 법선 방향이 유사한 인접 삼각형을 하나의 표면 패치로 묶고, 패치의 곡률과 화면에 투영된 면적에 따라 Gaussian 개수를 조절할 수 있다. 평탄한 부분은 더 적은 수의 넓은 Gaussian으로 덮고 윤곽, 재질 경계, 곡률이 큰 부분은 촘촘하게 유지하는 방식이다. 이때 원본 삼각형 단위의 경계 검사와 UV 보간도 패치에 맞게 바꿔야 한다. 같은 시점에서 splat 수와 GPU 시간, 윤곽 오차를 함께 측정하면 시각적 품질을 유지하면서 Polygon과의 성능 차이를 얼마나 줄일 수 있는지 검증할 수 있다.

**모델별 렌더링 비용.** 모델별 출력 검사에서 나무 6개를 그리기 위해 GPU에 전달한 splat은 약 646만 개로, 12종을 각각 다른 시점에서 검사한 전체 splat 수의 67.6%를 차지했다. 후속 실험에서는 동일한 카메라 경로에서 나무만 Polygon으로 유지하는 방식과 화면에 투영된 크기에 따라 LOD를 조절하는 방식의 GPU 시간을 비교할 수 있다.

**평가 범위.** 이번 실험은 한 종류의 GPU와 주간 조명에서 정적 장면을 대상으로 진행했으며, 화질 평가는 Polygon 렌더링 결과를 기준으로 했다. 추가 촬영에서는 소품 영역의 평균 오차를 계산했다. 후속 실험에서는 윤곽과 내부 영역의 오차를 분리하고, 기둥이나 커튼이 시야를 가리지 않는 이동 경로에서도 근접 화질을 측정할 계획이다.

**조명과 메모리.** 사전에 계산한 조명 프로브는 소품 이동에 따른 Indirect Lighting의 변화를 반영하지 못하며, SSGI의 반사광 계산 범위도 화면 안으로 제한된다. 향후 이동한 소품 주변의 프로브만 갱신하고 사용하지 않는 LOD의 splat 버퍼를 해제해 화질과 메모리 사용량의 변화를 평가할 수 있다.

**초기 전환 지연.** 전체 장면에서 splat 캐시를 사용하지 않은 세 차례의 실험 결과, 메시 변환과 GPU 업로드 시간의 중앙값은 각각 35.84 ms와 62.96 ms로 측정되었다. 변환 결과를 미리 캐시에 저장하거나 GPU 전송을 비동기로 처리하면 사용자가 처음 렌더링 방식을 전환할 때 발생하는 지연을 줄일 수 있다.

### 참고문헌

- Kerbl et al. (2023). [3D Gaussian Splatting for Real-Time Radiance Field Rendering](https://repo-sam.inria.fr/fungraph/3d-gaussian-splatting/). ACM TOG 42(4).
- Huang et al. (2024). [2D Gaussian Splatting for Geometrically Accurate Radiance Fields](https://surfsplatting.github.io/). SIGGRAPH.
- Guédon & Lepetit (2024). [SuGaR: Surface-Aligned Gaussian Splatting for Efficient 3D Mesh Reconstruction and High-Quality Mesh Rendering](https://anttwo.github.io/sugar/). CVPR.

### 관련 오픈소스

- Scolari (2025). [Mesh2Splat: Fast Mesh to 3D Gaussian Splat Conversion](https://github.com/electronicarts/mesh2splat). Electronic Arts.

### 장면 출처와 실험 자료

*Frank Meinl & Anton Kaplanyan (2022). [Intel Sample Library](https://www.intel.com/content/www/us/en/developer/topic-technology/graphics-processing-research/samples.html), Sponza 및 추가 패키지([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)). Sponza Addon Package Crew / Katica Putica, Cristiano Siqueira, Timothy Heath, Justin Prazen, Sebastian Herholz, Bruce Cherniak, Anton Kaplanyan. 참고 사진 제공 Katica Putica (Princino.photo). [Poly Haven](https://polyhaven.com/models)의 [Camera 01](https://polyhaven.com/a/Camera_01) 등 소품 12종을 배치하고 조명과 시점을 설정해 렌더링했다.*

[프레임별 측정값](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/data/timings.csv) | [12종 출력 검사](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/data/coverage.csv) | [실험 버전](https://github.com/SanyoEntertain/vulkan-metaverse/commit/2484826824e15db6b32e2753715d684d4cae4521) | [영상](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/688a852f6a8ac3c70d2311917206c622468a0891/report/media/comparison.mp4)
