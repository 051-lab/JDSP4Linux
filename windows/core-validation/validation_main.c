#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jdsp_header.h"

#define BLOCK_FRAMES 256
#define TOTAL_FRAMES 8192
#define SAMPLE_RATE 48000.0f

typedef int (*configure_fn)(JamesDSPLib* dsp);

typedef struct {
    double rms;
    double difference;
    uint64_t hash;
    int finite;
} metrics;

static char* read_text_file(const char* path)
{
    FILE* file = fopen(path, "rb");
    if(file == NULL)
        return NULL;
    if(fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long length = ftell(file);
    if(length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    char* contents = (char*)malloc((size_t)length + 1);
    if(contents == NULL) {
        fclose(file);
        return NULL;
    }
    size_t read = fread(contents, 1, (size_t)length, file);
    fclose(file);
    if(read != (size_t)length) {
        free(contents);
        return NULL;
    }
    contents[length] = '\0';
    return contents;
}

static void fill_input(float* left, float* right)
{
    const double pi = 3.14159265358979323846;
    for(size_t i = 0; i < TOTAL_FRAMES; ++i) {
        double time = (double)i / SAMPLE_RATE;
        left[i] = (float)(0.08 * sin(2.0 * pi * 440.0 * time) +
                          0.03 * sin(2.0 * pi * 2200.0 * time));
        right[i] = (float)(0.07 * sin(2.0 * pi * 550.0 * time) +
                           0.02 * sin(2.0 * pi * 1800.0 * time));
    }
}

static metrics calculate_metrics(const float* left,
                                 const float* right,
                                 const float* original_left,
                                 const float* original_right)
{
    metrics output = {0};
    output.finite = 1;
    output.hash = UINT64_C(1469598103934665603);
    double sum = 0.0;
    double difference = 0.0;
    for(size_t i = 0; i < TOTAL_FRAMES; ++i) {
        const float samples[2] = {left[i], right[i]};
        const float originals[2] = {original_left[i], original_right[i]};
        for(size_t channel = 0; channel < 2; ++channel) {
            float value = samples[channel];
            if(!isfinite(value))
                output.finite = 0;
            sum += (double)value * value;
            difference += fabs((double)value - originals[channel]);
            const unsigned char* bytes = (const unsigned char*)&value;
            for(size_t byte = 0; byte < sizeof(float); ++byte) {
                output.hash ^= bytes[byte];
                output.hash *= UINT64_C(1099511628211);
            }
        }
    }
    output.rms = sqrt(sum / (TOTAL_FRAMES * 2.0));
    output.difference = difference / (TOTAL_FRAMES * 2.0);
    return output;
}

static int configure_bypass(JamesDSPLib* dsp)
{
    (void)dsp;
    return 1;
}

static int configure_post_gain(JamesDSPLib* dsp)
{
    JamesDSPSetPostGain(dsp, -6.0);
    return 1;
}

static int configure_tone(JamesDSPLib* dsp)
{
    double frequencies[15] = {
        25.0, 40.0, 63.0, 100.0, 160.0, 250.0, 400.0, 630.0,
        1000.0, 1600.0, 2500.0, 4000.0, 6300.0, 10000.0, 16000.0
    };
    double gains[15] = {
        0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -3.0, -3.0,
        6.0, 5.0, -2.0, -3.0, 0.0, 0.0, 0.0
    };
    MultimodalEqualizerAxisInterpolation(dsp, 0, 5, frequencies, gains);
    MultimodalEqualizerEnable(dsp, 1);
    return 1;
}

static int configure_graphic_eq(JamesDSPLib* dsp)
{
    char response[] = "GraphicEQ: 20 0; 100 0; 1000 6; 5000 -4; 20000 0";
    ArbitraryResponseEqualizerStringParser(dsp, response);
    ArbitraryResponseEqualizerEnable(dsp, 1);
    return 1;
}

static int configure_compressor(JamesDSPLib* dsp)
{
    double frequencies[7] = {95.0, 200.0, 400.0, 800.0, 1600.0, 3400.0, 7500.0};
    double gains[7] = {-1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0};
    CompressorSetParam(dsp, 0.8f, 4, 1, 1);
    CompressorSetGain(dsp, frequencies, gains, 1);
    CompressorEnable(dsp, 1);
    return 1;
}

static int configure_convolver(JamesDSPLib* dsp)
{
    float impulse[12] = {0.5f, 0.0f, 0.25f, 0.0f, -0.1f, 0.0f,
                         0.05f, 0.0f, 0.025f, 0.0f, 0.01f, 0.0f};
    if(!Convolver1DLoadImpulseResponse(dsp, impulse, 1, 12, 1))
        return 0;
    Convolver1DEnable(dsp);
    return 1;
}

static int configure_reverb(JamesDSPLib* dsp)
{
    Reverb_SetParam(dsp, 0);
    ReverbEnable(dsp);
    return 1;
}

static int configure_stereo_and_tube(JamesDSPLib* dsp)
{
    StereoEnhancementSetParam(dsp, 0.6f);
    StereoEnhancementEnable(dsp);
    VacuumTubeSetGain(dsp, 0.6);
    VacuumTubeEnable(dsp);
    return 1;
}

static int configure_ddc(JamesDSPLib* dsp)
{
    char* text = read_text_file(JDSP_TEST_ASSET_DIR "/Butterworth.vdc");
    if(text == NULL)
        return 0;
    int parsed = DDCStringParser(dsp, text);
    free(text);
    if(parsed <= 0)
        return 0;
    return DDCEnable(dsp, 1) > 0;
}

static int configure_liveprog(JamesDSPLib* dsp)
{
    char* text = read_text_file(JDSP_TEST_ASSET_DIR "/hadamVerb.eel");
    if(text == NULL)
        return 0;
    int parsed = LiveProgStringParser(dsp, text);
    free(text);
    if(parsed <= 0)
        return 0;
    LiveProgEnable(dsp);
    return 1;
}

static int run_case(const char* name, configure_fn configure, int must_modify)
{
    float input_left[TOTAL_FRAMES];
    float input_right[TOTAL_FRAMES];
    float output_left[TOTAL_FRAMES];
    float output_right[TOTAL_FRAMES];
    fill_input(input_left, input_right);
    memcpy(output_left, input_left, sizeof(output_left));
    memcpy(output_right, input_right, sizeof(output_right));

    JamesDSPLib* dsp = (JamesDSPLib*)calloc(1, sizeof(JamesDSPLib));
    if(dsp == NULL) {
        fprintf(stderr, "FAIL %-18s core allocation failed\n", name);
        return 0;
    }
    JamesDSPInit(dsp, BLOCK_FRAMES, SAMPLE_RATE);
    if(!JamesDSPGetMutexStatus(dsp) || !configure(dsp)) {
        fprintf(stderr, "FAIL %-18s configuration failed\n", name);
        JamesDSPFree(dsp);
        free(dsp);
        return 0;
    }

    for(size_t offset = 0; offset < TOTAL_FRAMES; offset += BLOCK_FRAMES) {
        dsp->processFloatDeinterleaved(dsp,
                                       input_left + offset,
                                       input_right + offset,
                                       output_left + offset,
                                       output_right + offset,
                                       BLOCK_FRAMES);
    }

    metrics result = calculate_metrics(output_left, output_right, input_left, input_right);
    JamesDSPFree(dsp);
    free(dsp);

    int modified = result.difference > 1.0e-7;
    int passed = result.finite && (must_modify ? modified : !modified);
    printf("%s %-18s rms=%0.8f mean_delta=%0.8f hash=%016llx\n",
           passed ? "PASS" : "FAIL",
           name,
           result.rms,
           result.difference,
           (unsigned long long)result.hash);
    fflush(stdout);
    return passed;
}

static int run_dual_instance_case(void)
{
    float left_a[BLOCK_FRAMES];
    float right_a[BLOCK_FRAMES];
    float left_b[BLOCK_FRAMES];
    float right_b[BLOCK_FRAMES];
    for(size_t i = 0; i < BLOCK_FRAMES; ++i) {
        left_a[i] = right_a[i] = 0.02f;
        left_b[i] = right_b[i] = 0.02f;
    }

    JamesDSPLib* first = (JamesDSPLib*)calloc(1, sizeof(JamesDSPLib));
    JamesDSPLib* second = (JamesDSPLib*)calloc(1, sizeof(JamesDSPLib));
    if(first == NULL || second == NULL) {
        free(first);
        free(second);
        fprintf(stderr, "FAIL %-18s core allocation failed\n", "dual_instance");
        return 0;
    }
    JamesDSPInit(first, BLOCK_FRAMES, SAMPLE_RATE);
    JamesDSPInit(second, BLOCK_FRAMES, SAMPLE_RATE);
    JamesDSPSetPostGain(first, -6.0);
    configure_tone(second);
    first->processFloatDeinterleaved(first, left_a, right_a, left_a, right_a, BLOCK_FRAMES);
    second->processFloatDeinterleaved(second, left_b, right_b, left_b, right_b, BLOCK_FRAMES);

    int passed = isfinite(left_a[0]) && isfinite(left_b[0]) &&
                 fabs(left_a[0] - left_b[0]) > 1.0e-7;
    JamesDSPFree(first);
    JamesDSPFree(second);
    free(first);
    free(second);
    printf("%s %-18s first=%0.8f second=%0.8f\n",
           passed ? "PASS" : "FAIL",
           "dual_instance",
           left_a[0],
           left_b[0]);
    fflush(stdout);
    return passed;
}

int main(void)
{
    int passed = 1;
    JamesDSPGlobalMemoryAllocation();

    passed &= run_case("bypass", configure_bypass, 0);
    passed &= run_case("post_gain", configure_post_gain, 1);
    passed &= run_case("tone", configure_tone, 1);
    passed &= run_case("graphic_eq", configure_graphic_eq, 1);
    passed &= run_case("compressor", configure_compressor, 1);
    passed &= run_case("convolver", configure_convolver, 1);
    passed &= run_case("reverb", configure_reverb, 1);
    passed &= run_case("stereo_tube", configure_stereo_and_tube, 1);
    passed &= run_case("ddc", configure_ddc, 1);
    passed &= run_case("liveprog", configure_liveprog, 1);
    passed &= run_dual_instance_case();

    JamesDSPGlobalMemoryDeallocation();
    printf("%s Windows core validation gate\n", passed ? "PASS" : "FAIL");
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
