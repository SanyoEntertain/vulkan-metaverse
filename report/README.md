# Vulkan에서 폴리곤과 표면 가우시안의 렌더링 비교

[![Sponza 중정의 소품 96개를 표면 가우시안으로 렌더링한 장면](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/courtyard.png)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/comparison.mp4)

*그림 1. Sponza 중정의 주간 장면. 건물과 커튼, 담쟁이, 사이프러스는 폴리곤으로 유지하고 소품 96개만 가우시안으로 전환했다. 비교 영상의 1.5초 지점이다.*

[비교 영상 보기 · MP4 12초](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/comparison.mp4)  ·  [GIF 미리보기](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/preview.gif)  ·  [원본 이미지](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/courtyard.png)

## 1. 서론

### 연구 동기와 문제

가상 전시 공간에서는 사용자가 멀리서 본 물체에 다가가 재질과 윤곽을 살핀다. 이때 같은 소품을 다른 방식으로 그리더라도 위치와 그림자, 금속의 반사와 얇은 잎의 실루엣이 이어져야 한다. 또 시점을 움직일 때마다 렌더링 비용이 달라지므로 한 장의 정지 화면만으로 표현 방식을 선택하기 어렵다.

이 연구의 질문은 두 가지다. 기존 glTF 메시의 표면을 가우시안으로 덮으면 원래 모습이 얼마나 유지되는가? 같은 장면에서 소품만 바꿀 때 GPU 시간과 메모리는 얼마나 더 필요한가?

### 주요 기여

- **표현 전환** · 같은 종류의 소품을 한 번에 전환하고, 두 경로에서 좌표 변환과 물리 기반 재질, 광원 및 그림자를 공유하도록 구현했다.
- **반복 측정** · 중정 전체를 훑는 경로와 카메라 소품을 가까이 도는 경로에서 배경 비용, 프레임 시간과 영상 오차를 분리해 측정했다.
- **선택 기준** · 소품 96개를 전환했을 때 GPU 시간은 12.09 ms에서 21.03 ms로 늘었다. 전체 화면의 유사도와 작은 영역의 오차를 함께 살펴 전환의 비용과 효과를 평가했다.

## 2. 관련 연구

### 영상 기반 복원과 메시 기반 변환

[Kerbl 등(2023)](https://repo-sam.inria.fr/fungraph/3d-gaussian-splatting/)은 여러 시점의 사진에서 얻은 희소 점으로 시작해 3차원 가우시안의 위치와 공분산을 최적화하고 표본 밀도를 조절했다. [Huang 등(2024)](https://surfsplatting.github.io/)은 방향이 있는 평면 원판을 사용하고 광선과 원판의 교차점을 계산해 여러 시점에서 얇은 표면의 일관성을 높였다.

[Guédon과 Lepetit(2024)](https://anttwo.github.io/frosting/)은 복원한 메시 주변에 두께가 달라지는 가우시안 층을 학습해 잔디와 털을 편집할 수 있게 했다. [Scolari(2025)](https://github.com/electronicarts/mesh2splat)는 기존 메시와 재질에서 가우시안을 직접 만드는 Mesh2Splat을 공개했다.

| 접근법 | 입력 및 생성 방식 | 편집 또는 렌더링 단위 |
|---|---|---|
| 3DGS · 2DGS | 다중 시점 영상에서 최적화 | 공간 타원체 또는 평면 원판 |
| Gaussian Frosting | 복원 메시와 가변 두께 층 학습 | 메시와 함께 변형되는 가우시안 |
| Mesh2Splat | 메시와 텍스처에서 직접 변환 | 변환한 3차원 가우시안 |
| 본 시스템 | 삼각형을 면적에 따라 분할 | 원본 정점을 참조하는 표면 셀 |

본 시스템은 직접 변환 방식에 속한다. 셀마다 원본 삼각형의 정점 번호와 분할 위치를 저장하고, 렌더링할 때 재질 좌표를 다시 계산한다. 이 구조 덕분에 동일한 텍스처와 광원을 유지한 채 그룹별로 표현을 바꾸어 비교할 수 있다.

## 3. 방법론

### 3.1 시스템 파이프라인

![glTF 장면 합성부터 표현 선택, 조명, 후처리와 출력까지의 구조](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/pipeline.png)

*그림 2. 두 경로가 공통으로 사용하는 단계와 표현별 처리 단계. 표면 표본은 삼각형에서 결정적으로 생성하므로 별도의 영상 학습이나 신경망 추론이 필요하지 않다.*

### 3.2 장면 배치와 표면 표본 생성

**좌표계 통합.** 노드의 지역 변환을 부모부터 곱해 모델 내부 변환 N을 구한다. 소품의 축 정렬 경계 상자에서 바닥 중심 b를 구하고 이를 목표 위치 t에 맞춘다. 균일 배율 s와 Y축 회전각 θ를 적용할 때 정점 p의 클립 좌표는 다음과 같다.

> `p_clip = P V T(t) R_y(θ) S(s) T(−b) N p`

P와 V는 투영 및 뷰 행렬이다. 바닥 중심을 원점으로 옮긴 뒤 크기와 방향을 바꾸므로 회전해도 접지점이 고정된다. 같은 에셋의 반복 배치는 기하와 재질을 공유하고 각 배치의 변환과 경계 상자를 따로 관리한다.

**면적에 따른 분할.** 프리미티브마다 삼각형 수 F로 고밀도 예산 B를 정한다. 면적 A인 삼각형의 각 변을 n등분하고 크기가 같은 삼각형 셀 n × n개를 만든다. 아래에서 ΣA는 유효한 면적의 합이다.

> `B = clamp(96 √F, 2048, 65536)       n = floor(clamp(√(B A / ΣA), 1, 255))`

![원본 삼각형의 분할과 타원형 가우시안 배치 예시](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/sampling.png)

*그림 3. 각 변을 3등분한 예시. 진한 색은 중심에서 가중치가 큰 영역이다. 실제 셰이더는 원본 삼각형 밖의 기여를 제거한다.*

중간과 낮은 밀도에서는 예산을 각각 1/4과 1/16로 줄인다. 면적이 양수인 삼각형에는 최소 한 개의 표본을 남겨 작은 면이 사라지는 일을 막는다. 따라서 B는 추가 분할을 조절하며, 총 표본 수가 B를 넘을 수 있다.

### 3.3 깊이 선별과 조명 합성

16바이트 표본 하나에 정점 번호 세 개와 셀 좌표, 분할 수, 방향을 담는다. GPU는 셀 중심에서 네 꼭짓점을 만들고 삼각형의 무게중심 좌표로 위치, 법선, 접선과 재질별 UV를 보간한다.

불투명 표면은 먼저 가장 가까운 깊이를 기록한다. 정규화 반경 r이 1 이하이고 깊이 검사를 통과한 조각만 아래 가중치로 누적한다. C는 직접광과 간접광 등 각 출력 채널이다.

> `w = exp(−4.5 r²)                       C = Σ(w_i C_i) / Σw_i`

누적값을 정규화한 뒤 같은 깊이 버퍼에 폴리곤을 그린다. 반투명 재질은 셀 경계를 잘라 중첩을 제한하고 별도로 합성한다. 그림자는 원본 메시로 계산한다.

환경에 배치한 12 × 8 × 12개 프로브에서 각각 128개 방향을 추적해 저주파 간접광과 여섯 방향의 반사 정보를 미리 계산한다. 실행 시 주변 프로브 8개를 보간하고, 가로와 세로 해상도를 절반으로 줄인 화면에서 16개 이웃을 조사해 화면 공간 간접광(SSGI)을 보완한다.

## 4. 실험 및 결과

### 4.1 실험 설정

Intel Sponza의 건물, 커튼, 담쟁이와 사이프러스 두 그루에 Poly Haven 소품 12종을 6개 또는 10개씩 배치했다. 장면 전체는 고유 프리미티브 498개, 텍스처 138개로 구성된다. 별도 검사에서 12종을 하나씩 분리했을 때 전부 예상한 그리기 호출 수와 일치했고 가우시안 픽셀이 관찰됐다.

**실행 환경.** Fedora Linux 44, Ryzen 5 5600, GeForce RTX 4060, 드라이버 620.85.02, Vulkan 1.4.357, Release 빌드에서 실행했다. 1280 × 720 해상도와 주간 조명, 고밀도 LOD, 표본 배율 1을 고정하고 프로브 간접광과 반사, SSGI를 켰다.

**비교 절차.** 전체 경로는 96개 소품을 대상으로 좌우를 둘러본다. 근접 경로는 카메라 소품 10개만 남기고 대표 한 대를 중심으로 거리를 바꾸며 한 바퀴 돈다. 경로별로 소품을 숨긴 배경, 폴리곤, 가우시안의 순서를 순환해 세 번 반복했다. 각 180프레임 중 처음 15개와 마지막 1개를 제외하고 조건마다 492개를 합쳤다. 캡처는 별도로 실행했다.

### 4.2 정량 평가

| 경로 | 표현 | 프레임 | GPU 중앙값 | GPU p95 | FPS | 할당량(MiB) |
|---|---|---:|---:|---:|---:|---:|
| 전체 | 배경 | 16.67 | 8.27 | 8.53 | 60.0 | 2,213.08 |
| 전체 | 폴리곤 | 16.67 | 12.09 | 12.62 | 60.0 | 2,213.08 |
| 전체 | 가우시안 | 21.47 | 21.03 | 22.20 | 46.6 | 2,309.29 |
| 근접 | 배경 | 16.67 | 4.34 | 5.45 | 60.0 | 2,213.08 |
| 근접 | 폴리곤 | 16.67 | 4.47 | 5.65 | 60.0 | 2,213.08 |
| 근접 | 가우시안 | 16.67 | 4.99 | 6.30 | 60.0 | 2,244.49 |

*표 1. 시간 단위는 ms다. 프레임은 FIFO 표시 대기를 포함한 중앙값, FPS는 1,000을 해당 값으로 나눈 값이다. GPU p95는 95백분위수다. 할당량은 뷰어가 유지하는 Vulkan 버퍼와 이미지의 합으로, 전체 VRAM 점유량과 다르다.*

![두 경로에서 세 가지 조건별 GPU 시간 중앙값](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/timing.png)

*그림 4. 근접 경로에서는 표시 대기 때문에 두 표현의 GPU 시간 차이가 FPS에 거의 드러나지 않았다.*

전체 경로에서 가우시안은 폴리곤보다 GPU 시간이 8.94 ms(73.9%) 길었다. 가우시안 깊이 검사와 누적, 정규화 구간의 중앙값만 8.71 ms였다. 원본 메시를 유지하면서 표본 버퍼 66.20 MiB와 추가 렌더 타깃 30.00 MiB를 확보해 총할당량은 약 96.21 MiB 증가했다.

### 4.3 영상 비교와 국소 오차

[![전체 장면과 카메라 근접 경로의 좌우 비교 GIF](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/preview.gif)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/comparison.mp4)

[![상단은 중정 전체, 하단은 카메라 근접 장면의 폴리곤과 가우시안 비교](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/frames.png)](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/comparison.mp4)

*그림 5. 왼쪽은 폴리곤, 오른쪽은 표면 가우시안이다. 위는 3초, 아래는 6초다. [스틸 컷](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/frames.png) · [전체 영상](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/comparison.mp4)*

**0~6초 · 중정 전체.** 시선을 좌우로 돌려도 기둥과 커튼의 가림 관계, 오른쪽의 금속 잔과 조각상 위치가 일치한다. 차이는 화면 아래쪽의 가는 잎과 장식 경계에 집중된다.

**6~12초 · 카메라 근접.** 초반에는 렌즈 테두리와 바닥에 놓인 끈의 곡선이 두 화면에서 거의 겹친다. 8초 부근에는 시점이 기둥과 커튼을 지나면서 두 화면 모두 소품이 가려지고, 이어서 뒷면이 나타난다.

![잎과 금속 장식의 폴리곤, 가우시안, 절대 차이 확대](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/detail.png)

*그림 6. 3.0초에서 왼쪽 위 기준 (360, 452)부터 192 × 128픽셀을 확대한 결과. 왼쪽부터 폴리곤, 가우시안, RGB 채널 평균 절대 차이의 4배다. 밝을수록 차이가 크다.*

| 경로 | RGB MAE | PSNR (dB) | 휘도 SSIM | 시간차 MAE |
|---|---:|---:|---:|---:|
| 전체 | 0.0582 | 49.19 | 0.99909 | 0.1117 |
| 근접 | 0.0499 | 48.23 | 0.99936 | 0.0871 |

*표 2. 경로별 인코딩 전 180쌍을 8비트 RGB로 비교했다. PSNR은 전체 평균제곱오차로, SSIM은 8 × 8 휘도 블록별로 구했다. 시간차 MAE는 연속 프레임 변화량의 차이를 179쌍에 걸쳐 평균한 값이다.*

폴리곤을 기준으로 본 3.0초 프레임의 평균 절대 오차(MAE)는 0.054였다. 오차 지도를 보고 고른 그림 6에서는 0.718로 약 13배였다. 공통 배경이 차지하는 비율이 큰 만큼 전체 화면 유사도만으로 얇은 경계의 품질을 판단하기 어렵다.

## 5. 결론 및 향후 과제

### 어떤 상황에서 전환할 것인가

동일한 재질과 조명 아래에서 메시를 표면 가우시안으로 바꾸고, 소품의 종류별로 두 표현을 함께 그릴 수 있었다. 중정 전체의 구조적 유사도(SSIM)는 0.99909였지만, 소품 96개를 모두 전환하면 프레임 시간 중앙값이 21.47 ms로 늘어 60 FPS에 필요한 16.67 ms를 넘겼다.

반면 카메라 소품만 전환한 근접 경로에서는 GPU 시간이 0.52 ms 늘었고 표시 속도는 약 60 FPS로 유지됐다. 이 장비에서 60 FPS를 목표로 한다면 중정 전체는 폴리곤으로 유지하고, 직접 비교하거나 편집할 대상부터 한 종류씩 전환하는 편이 적절하다.

### 한계와 다음 실험

**표본이 집중되는 모델.** 종류별 검사에서 나무 소품 6개가 제출한 표본은 646만 개였다. 이는 12종을 각기 다른 시점에서 검사해 합산한 표본의 67.6%다. 실제 프레임에서 차지하는 시간 비율은 별도 측정이 필요하다. 다음 실험에서는 이 나무만 폴리곤으로 남긴 경우와, 화면에 투영된 크기에 따라 밀도를 바꾼 경우를 같은 경로에서 비교할 수 있다.

**평가 범위.** 한 GPU와 주간 조명에서 정적 장면을 평가했다. 폴리곤과의 일치도는 실물과의 정확도를 뜻하지 않는다. 카메라가 가려진 구간도 포함되므로 물체별 마스크를 사용해 노출된 영역과 윤곽의 오차를 따로 측정하고, 충돌을 피한 경로에서도 반복할 필요가 있다.

**조명과 메모리.** 미리 계산한 프로브에는 소품 재배치에 따른 간접광 변화가 반영되지 않는다. 화면 공간 기법도 화면 밖의 반사광을 놓칠 수 있다. 이동한 소품 주변의 프로브만 갱신하고, 사용하지 않는 밀도 단계의 표본을 해제할 때의 화질과 메모리 변화를 측정하는 것이 다음 과제다.

**초기화 비용.** 전체 경로에서 표본 캐시를 사용하지 않았을 때 표면 변환과 업로드에 각각 35.84 ms와 62.96 ms가 걸렸다. 세 실행의 중앙값으로, 표 1의 정상 상태 프레임 시간과 구분된다. 사용자가 처음 표현을 바꿀 때 생기는 지연은 미리 변환한 표본을 읽거나 비동기로 전송해 줄일 수 있다.

### 참고문헌

- Kerbl et al. (2023). [3D Gaussian Splatting for Real-Time Radiance Field Rendering](https://repo-sam.inria.fr/fungraph/3d-gaussian-splatting/). ACM TOG 42(4).
- Huang et al. (2024). [2D Gaussian Splatting for Geometrically Accurate Radiance Fields](https://surfsplatting.github.io/). SIGGRAPH.
- Guédon & Lepetit (2024). [Gaussian Frosting: Editable Complex Radiance Fields with Real-Time Rendering](https://anttwo.github.io/frosting/). ECCV.
- Scolari (2025). [Mesh2Splat: Fast Mesh to 3D Gaussian Splat Conversion](https://github.com/electronicarts/mesh2splat). Electronic Arts.

### 장면 출처와 실험 자료

*Frank Meinl & Anton Kaplanyan (2022). [Intel Sample Library](https://www.intel.com/content/www/us/en/developer/topic-technology/graphics-processing-research/samples.html), Sponza 및 추가 패키지([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)). Sponza Addon Package Crew — Katica Putica, Cristiano Siqueira, Timothy Heath, Justin Prazen, Sebastian Herholz, Bruce Cherniak, Anton Kaplanyan. 참고 사진 제공 Katica Putica · Princino.photo. [Poly Haven](https://polyhaven.com/models)의 [Camera 01](https://polyhaven.com/a/Camera_01) 등 소품 12종을 배치하고 조명과 시점을 설정해 렌더링했다.*

[프레임별 측정값](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/data/timings.csv)  ·  [12종 출력 검사](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/data/coverage.csv)  ·  [실험 버전](https://github.com/SanyoEntertain/vulkan-metaverse/commit/2484826824e15db6b32e2753715d684d4cae4521)  ·  [영상](https://raw.githubusercontent.com/SanyoEntertain/vulkan-metaverse/0bcd73e37daeabfee4d14443c0d383e50388e1c9/report/media/comparison.mp4)
