# 05 · Polygon / Gaussian 비교 절차

[통합 작업](README.md) · [기존 측정 기준](../performance.md) · [대상 확인](04-object-management.md)

**실제 비교 실험은 배치 및 카메라 확정 이후에 실행한다.** 아래는 실행 규약이며 결과표가 아니다.

## 조건과 케이스

Release와 GPU·드라이버·리비전·프리셋·노출·해상도·캐시·LOD를 고정한다. `--sweep`으로 12종을 확인한 뒤 대표 배치 주위의 회전과 거리 변화를 프레임 번호로 재생한다. 배경 측정도 대상을 숨긴 채 같은 경로를 사용한다. 환경은 항상 Polygon이다.

| 케이스 | 비교 방법 |
|---|---|
| A | `baseline`: 테스트 모델을 전부 숨긴 환경 |
| B/C | 기본: 지정한 한 종류의 모든 배치만 Polygon / Gaussian으로 비교 |
| D | `--mixed`: 다른 종류는 Polygon으로 유지. 이 경우 배경은 대상 종류만 숨긴 씬 |
| E/F | `--model all`: 기존 카메라 경로에서 96개를 한꺼번에 Polygon / Gaussian으로 비교. 뷰어의 `--gaussian tests`에 해당 |

## 도구

Python 3, NumPy, Pillow, FFmpeg(libx264)가 필요하다. `--` 뒤에는 뷰어나 실행 스크립트와 씬 옵션을 둔다. `--model` 반복 가능, 생략하면 **테스트 모델 12종을 각각 실험**한다. `--lod`, `--splat-scale`, GI 옵션은 한 번에 하나씩 바꾼다. 출력 디렉터리는 새 이름을 쓴다.

```sh
export GLTF_VIEWER="$PWD/build-release/gltf_viewer"
python3 scripts/compare-render.py results/run-01 --model camera --runs 3 --frames 180 -- \
  scripts/view-sponza.sh --preset Daylight --size 1280x720 --lod high \
  --splat-cache cache/splats --gi-cache cache/gi --probes --reflections --ssgi
```

`--visual-only`는 시간 측정 없이 영상만, `--no-video`는 측정만 실행한다. 기본은 두 작업을 별도 프로세스로 실행한다. 단독 뷰어의 `--metrics FILE.csv`와 `--sequence DIR`도 분리된다. 임시 BMP 두 세트 분량의 디스크가 필요하다.

## 지표와 산출물

- `manifest.json`: 명령·환경 로그·ID·리비전. `metrics.csv`: 첫 15프레임 및 마지막 제외, 직전 GPU 쿼리와 동일 프레임의 카운터 연결. 반복 실행마다 세 모드 순서를 순환하고 모든 유효 프레임을 합쳐 median/p95/p99를 계산한다.
- 그룹 추가 비용은 각 모드 중앙값에서 배경 중앙값을 뺀 값이다. 이를 배치 수(6·10 또는 96)로 나눈 값도 기록한다. 화면 밖 배치까지 포함한 환산치이므로 개별 draw의 시간이나 실제 가시 인스턴스당 비용은 아니다. 측정 잡음에 의한 음수도 보존한다.
- `frame_ms`는 FIFO 표시 대기 포함, `cpu_ms`는 프로세스 CPU 시간이다. GPU 구간은 광원 업로드+그림자, Gaussian 깊이·누적·정규화, Polygon+전체 BLEND, Resolve+SSGI, 후처리+UI다. Probe 셰이딩은 해당 표현 패스에 포함된다. 타임스탬프 구간은 단독 패스의 순수 실행 시간과 다를 수 있다.
- `splats`는 프러스텀을 통과한 draw의 제출 표본 수다. 개별 가시 픽셀 수가 아니다. `allocated_mib`는 뷰어의 지속 Vulkan 버퍼·이미지 할당 합계(호스트 가시 메모리 포함)이며 드라이버·스왑체인·ImGui·임시 스테이징·CPU 원본은 제외한다. Gaussian에서도 원본 메시와 그림자 프록시를 유지한다. `convert_ms`(캐시 읽기 포함), `upload_ms`, `cache_hits`는 누적 초기화 값이다.
- `summary.md`, `charts/`, `models/<ID>/metrics.json` 및 Polygon/Gaussian/좌우 비교 MP4를 남긴다. 인코딩 전 8비트 RGB MAE·PSNR, 8×8 블록 휘도 SSIM, 연속 프레임 차이의 오차를 계산한다. `difference.png`는 중간 프레임 평균 절대 오차 ×4다. 전체 화면 지표는 배경에 희석되므로 단독 영상과 경계·반사·깜빡임도 확인한다.
