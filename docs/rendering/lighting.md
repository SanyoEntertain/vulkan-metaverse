# 조명·그림자·간접광

[목차](../README.md) · [렌더링 구조](architecture.md) · [조명 UI](../ui.md)

기본 경로 외에 선택적으로 [베이크 Probe·로컬 반사·SSGI](../plans/01-gi.md)를 지원한다. 세 기능 모두 기본값은 끔이다.

## 일반 glTF 광원

`KHR_lights_punctual`의 점·스폿·방향광을 읽고 광원과 메시에 같은 모델 그룹의 가시성을 적용한다. [LightGrid](architecture.md#프레임-흐름)는 방향광과 범위가 없는 광원을 전역 목록에 놓는다. 일반 glTF 광원에는 개별 그림자를 생성하지 않는다.

## Sponza 프리셋

원본 본체의 광원 24개는 모두 강도가 0이다. 프리셋이 태양·하늘과 램프를 별도로 설정한다. `--sponza-lamps`는 본체의 전구와 마커 22쌍에 발광·점광원·정적 그림자를 연결한다. Daylight에서는 소등하고 Sunset·Night에서는 점등한다. 유리의 빛 번짐은 실제 굴절이 아니라 발광 근사다.

- 방향광 그림자는 정적 씬 경계에 맞춘 단일 4096² 맵이다. 카메라 이동만으로는 다시 그리지 않는다.
- 건물 램프는 반경 6 m에서 감쇠한다. 정적 그림자는 최대 24개용 12×12 아틀라스에 저장한다(512² 면 기준 D32 약 144 MiB). 밝기나 색온도만 바꾸면 아틀라스를 재사용한다.
- 절차적 하늘의 확산광·반사와 5방향 깊이 아틀라스로 환경광·하늘 차폐를 근사한다. GTAO는 간접광에만 적용한다. 이는 다중 반사 GI가 아니다.

확인은 `ctest --test-dir build-release -R lighting --output-on-failure`로 한다. Intel 원본의 램프 연결을 검사할 때는 다음 명령을 사용한다.

```sh
./build-release/lighting_tests tests/fixtures/lamp.gltf samples/sponza_samples/main_sponza/NewSponza_Main_glTF_003.gltf
```
