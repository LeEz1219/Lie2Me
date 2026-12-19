#pragma once

// MediaPipe Tasks 0.10.32 C ABI used by the native desktop libraries. Keep these
// declarations synchronized with that version's C structs and exported APIs.
// All arrays in a result belong to MediaPipe until the matching CloseResult.
#include <cstdint>

namespace sl::mp {
using std::uint32_t;

struct BaseOptions {
    const char* buffer = nullptr;
    uint32_t length = 0;
    const char* path = nullptr;
    int delegate = 0; // CPU
};
struct FaceOptions {
    BaseOptions base;
    int mode = 2, count = 2; // VIDEO
    float detection = .5f, presence = .5f, tracking = .5f;
    bool blendshapes = true, matrices = true;
    void (*callback)() = nullptr;
};
struct PoseOptions {
    BaseOptions base;
    int mode = 2, count = 2;
    float detection = .5f, presence = .5f, tracking = .5f;
    bool masks = false;
    void (*callback)() = nullptr;
};
struct DetectorOptions {
    BaseOptions base;
    int mode = 1; // IMAGE
    float detection = .55f, suppression = .3f;
    void (*callback)() = nullptr;
};

struct Landmark {
    float x, y, z;
    bool hasVisibility;
    float visibility;
    bool hasPresence;
    float presence;
    const char* name;
};
struct Category {
    int index;
    float score;
    const char* name;
    const char* displayName;
};
struct Matrix {
    uint32_t rows, cols;
    float* data; // column-major
};
struct Keypoint {
    float x, y;
    const char* label;
    float score;
};
struct Detection {
    Category* categories;
    uint32_t categoryCount;
    int left, top, bottom, right;
    Keypoint* keypoints;
    uint32_t keypointCount;
};

template<class T> struct List {
    T* data;
    uint32_t count;
};
using Landmarks = List<Landmark>;
using Categories = List<Category>;
struct FaceResult {
    List<Landmarks> faces;
    List<Categories> shapes;
    List<Matrix> matrices;
};
struct PoseResult {
    List<void*> masks;
    List<Landmarks> poses;
    List<Landmarks> world;
};
using Detections = List<Detection>;

static_assert(sizeof(BaseOptions) == 32 && sizeof(FaceOptions) == 64 &&
              sizeof(PoseOptions) == 64 && sizeof(DetectorOptions) == 56);
static_assert(sizeof(Landmark) == 40 && sizeof(Category) == 24 && sizeof(Matrix) == 16);
static_assert(sizeof(Detection) == 48 && sizeof(Keypoint) == 24 &&
              sizeof(FaceResult) == 48 && sizeof(PoseResult) == 48);

extern "C" {
void MpErrorFree(char*);
int MpImageCreateFromUint8Data(int, int, int, const std::uint8_t*, int, void**, char**);
void MpImageFree(void*);
int MpFaceLandmarkerCreate(const FaceOptions*, void**, char**);
int MpPoseLandmarkerCreate(const PoseOptions*, void**, char**);
int MpFaceDetectorCreate(const DetectorOptions*, void**, char**);
int MpFaceLandmarkerDetectForVideo(void*, void*, const void*, std::int64_t, FaceResult*, char**);
int MpPoseLandmarkerDetectForVideo(void*, void*, const void*, std::int64_t, PoseResult*, char**);
int MpFaceDetectorDetectImage(void*, void*, const void*, Detections*, char**);
void MpFaceLandmarkerCloseResult(FaceResult*);
void MpPoseLandmarkerCloseResult(PoseResult*);
void MpFaceDetectorCloseResult(Detections*);
int MpFaceLandmarkerClose(void*, char**);
int MpPoseLandmarkerClose(void*, char**);
int MpFaceDetectorClose(void*, char**);
}
} // namespace sl::mp
