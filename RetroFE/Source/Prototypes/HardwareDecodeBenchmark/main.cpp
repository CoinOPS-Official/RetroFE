// Single-video first GPU-frame availability. No upload, conversion or presentation.
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

using Clock = std::chrono::steady_clock;
static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
static void avcheck(int result, const char* operation) {
    if (result < 0) {
        char message[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(result, message, sizeof(message));
        throw std::runtime_error(std::string(operation) + ": " + message);
    }
}
struct FFResources {
    AVFormatContext* format = nullptr;
    AVCodecContext* codec = nullptr;
    AVBufferRef* device = nullptr;
    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    ~FFResources() {
        av_packet_free(&packet); av_frame_free(&frame); avcodec_free_context(&codec);
        av_buffer_unref(&device); avformat_close_input(&format);
    }
};
struct Result { double ms; std::string path; double probe = 0, device = 0, open = 0, feed = 0; };
static Result ffmpeg(const std::string& file, const std::string& api, AVBufferRef** retained) {
    FFResources r;
    const AVHWDeviceType type = av_hwdevice_find_type_by_name(api == "d3d11" ? "d3d11va" : api == "d3d12" ? "d3d12va" : api.c_str());
    if (type == AV_HWDEVICE_TYPE_NONE) throw std::runtime_error("Unknown hardware device");
    const auto start = Clock::now();
    avcheck(avformat_open_input(&r.format, file.c_str(), nullptr, nullptr), "open input");
    avcheck(avformat_find_stream_info(r.format, nullptr), "probe streams");
    const double probeMs = elapsed(start);
    const AVCodec* decoder = nullptr;
    const int stream = av_find_best_stream(r.format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    avcheck(stream, "find video stream");
    AVPixelFormat wanted = AV_PIX_FMT_NONE;
    for (int index = 0; const auto* config = avcodec_get_hw_config(decoder, index); ++index)
        if (config->device_type == type && (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {
            wanted = config->pix_fmt; break;
        }
    if (wanted == AV_PIX_FMT_NONE) throw std::runtime_error("Decoder has no requested hardware path");
    const auto deviceStart = Clock::now();
    if (retained && *retained) r.device = av_buffer_ref(*retained);
    else {
        avcheck(av_hwdevice_ctx_create(&r.device, type, nullptr, nullptr, 0), "create hardware device");
        if (retained) *retained = av_buffer_ref(r.device);
    }
    const double deviceMs = elapsed(deviceStart);
    const auto openStart = Clock::now();
    r.codec = avcodec_alloc_context3(decoder);
    if (!r.codec || !r.frame || !r.packet) throw std::runtime_error("Allocation failed");
    avcheck(avcodec_parameters_to_context(r.codec, r.format->streams[stream]->codecpar), "configure codec");
    r.codec->hw_device_ctx = av_buffer_ref(r.device);
    r.codec->thread_count = 1; // Match RetroFE's hardware decoder configuration.
    r.codec->opaque = &wanted;
    r.codec->get_format = [](AVCodecContext* context, const AVPixelFormat* formats) {
        const auto expected = *static_cast<AVPixelFormat*>(context->opaque);
        for (auto* f = formats; *f != AV_PIX_FMT_NONE; ++f) if (*f == expected) return expected;
        return AV_PIX_FMT_NONE; // Reject software fallback.
    };
    avcheck(avcodec_open2(r.codec, decoder, nullptr), "open decoder");
    const double openMs = elapsed(openStart);
    const auto feedStart = Clock::now();
    double firstSendMs = 0, sendMs = 0, receiveMs = 0;
    int packets = 0;
    bool eof = false;
    while (elapsed(start) < 15000) {
        const auto receiveStart = Clock::now();
        int received = avcodec_receive_frame(r.codec, r.frame);
        receiveMs += elapsed(receiveStart);
        if (received == 0) {
            const auto first = elapsed(start);
            if (r.frame->format != wanted || !r.frame->hw_frames_ctx)
                throw std::runtime_error("Output is not the requested GPU frame");
            const double feedMs = elapsed(feedStart);
            if (std::getenv("BENCH_TRACE"))
                std::cerr << "TRACE api=" << api << " packets=" << packets << " first_send_ms=" << firstSendMs
                          << " all_send_ms=" << sendMs << " all_receive_ms=" << receiveMs << '\n';
            return {first, av_get_pix_fmt_name(wanted), probeMs, deviceMs, openMs, feedMs};
        }
        if (received != AVERROR(EAGAIN)) avcheck(received, "receive first frame");
        if (eof) throw std::runtime_error("EOF before first frame");
        for (;;) {
            av_packet_unref(r.packet);
            const int read = av_read_frame(r.format, r.packet);
            if (read == AVERROR_EOF) { eof = true; avcheck(avcodec_send_packet(r.codec, nullptr), "flush decoder"); break; }
            avcheck(read, "read compressed packet");
            if (r.packet->stream_index == stream) {
                const auto sendStart = Clock::now();
                const int sent = avcodec_send_packet(r.codec, r.packet);
                const double packetMs = elapsed(sendStart);
                if (!packets++) firstSendMs = packetMs;
                sendMs += packetMs;
                avcheck(sent, "send video packet"); break;
            }
        }
    }
    throw std::runtime_error("Timeout waiting for first frame");
}
struct GstResources {
    GstElement* pipeline = nullptr;
    GstBus* bus = nullptr;
    ~GstResources() {
        if (pipeline) { gst_element_set_state(pipeline, GST_STATE_NULL); gst_object_unref(pipeline); }
        if (bus) gst_object_unref(bus);
    }
};
static Result gstreamer(const std::string& file, const std::string& api, const std::string& codec) {
    const std::string element = api == "vulkan" ? "vulkan" + codec + "dec" : api + codec + "dec";
    const std::string feature = "memory:" + (api == "d3d11" ? std::string("D3D11Memory") : api == "d3d12" ? "D3D12Memory" : "VulkanImage");
    const auto start = Clock::now();
    GstResources r;
    r.pipeline = gst_pipeline_new(nullptr);
    GstElement* source = gst_element_factory_make("filesrc", nullptr);
    GstElement* demux = gst_element_factory_make("qtdemux", nullptr);
    GstElement* parser = gst_element_factory_make((codec + "parse").c_str(), nullptr);
    GstElement* decoder = gst_element_factory_make(element.c_str(), nullptr);
    GstElement* filter = gst_element_factory_make("capsfilter", nullptr);
    GstElement* sink = gst_element_factory_make("appsink", nullptr);
    if (!source || !demux || !parser || !decoder || !filter || !sink) {
        for (auto* e : {source, demux, parser, decoder, filter, sink}) if (e) gst_object_unref(e);
        throw std::runtime_error("Missing pipeline element, decoder=" + element);
    }
    gst_bin_add_many(GST_BIN(r.pipeline), source, demux, parser, decoder, filter, sink, nullptr);
    g_object_set(source, "location", file.c_str(), nullptr);
    g_object_set(sink, "sync", FALSE, "max-buffers", 1u, "drop", FALSE, "wait-on-eos", FALSE, nullptr);
    GstCaps* caps = gst_caps_new_empty_simple("video/x-raw");
    gst_caps_set_features(caps, 0, gst_caps_features_new(feature.c_str(), nullptr));
    g_object_set(filter, "caps", caps, nullptr); gst_caps_unref(caps);
    if (!gst_element_link(source, demux) || !gst_element_link_many(parser, decoder, filter, sink, nullptr))
        throw std::runtime_error("Cannot link requested GPU-memory pipeline");
    g_signal_connect(demux, "pad-added", G_CALLBACK(+[](GstElement*, GstPad* pad, gpointer data) {
        GstCaps* padCaps = gst_pad_get_current_caps(pad);
        bool video = padCaps && g_str_has_prefix(gst_structure_get_name(gst_caps_get_structure(padCaps, 0)), "video/");
        if (padCaps) gst_caps_unref(padCaps);
        if (!video) return;
        GstPad* target = gst_element_get_static_pad(GST_ELEMENT(data), "sink");
        if (!gst_pad_is_linked(target)) gst_pad_link(pad, target);
        gst_object_unref(target);
    }), parser);
    r.bus = gst_element_get_bus(r.pipeline);
    if (gst_element_set_state(r.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
        throw std::runtime_error("Cannot start GPU decode pipeline");
    while (elapsed(start) < 15000) {
        GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 1000000);
        if (sample) {
            const auto first = elapsed(start);
            const auto* features = gst_caps_get_features(gst_sample_get_caps(sample), 0);
            bool gpu = features && gst_caps_features_contains(features, feature.c_str());
            gst_sample_unref(sample);
            if (!gpu) throw std::runtime_error("Output is not requested GPU memory");
            return {first, element + " " + feature};
        }
        GstMessage* message = gst_bus_pop_filtered(r.bus, GST_MESSAGE_ERROR);
        if (message) {
            GError* error = nullptr; gchar* debug = nullptr;
            gst_message_parse_error(message, &error, &debug);
            const std::string text = error ? error->message : "Pipeline error";
            if (error) g_error_free(error); g_free(debug); gst_message_unref(message);
            throw std::runtime_error(text);
        }
    }
    throw std::runtime_error("Timeout waiting for first GPU sample");
}
int main(int argc, char** argv) {
    if (argc != 7 && argc != 8) { std::cerr << "usage: hardware_decode_benchmark backend api file h264|h265 trials csv [reuse-device]\n"; return 2; }
    const std::string backend = argv[1], api = argv[2], file = argv[3], codec = argv[4];
    if (backend == "gstreamer") gst_init(nullptr, nullptr);
    std::ofstream csv(argv[6]);
    csv << "backend,api,trial,first_decoded_ms,path,error,probe_ms,device_ms,codec_open_ms,feed_to_frame_ms\n";
    bool failed = false;
    struct RetainedDevice { AVBufferRef* ref = nullptr; ~RetainedDevice() { av_buffer_unref(&ref); } } retained;
    for (int trial = 0; trial < std::stoi(argv[5]); ++trial) {
        try {
            const auto result = backend == "ffmpeg" ? ffmpeg(file, api, argc == 8 ? &retained.ref : nullptr) : gstreamer(file, api, codec);
            csv << backend << ',' << api << ',' << trial << ',' << result.ms << ',' << result.path << ",,";
            if (backend == "ffmpeg") csv << result.probe << ',' << result.device << ',' << result.open << ',' << result.feed;
            else csv << ",,,";
            csv << '\n';
            std::cout << backend << ' ' << api << " trial=" << trial << " decoded_ms=" << result.ms << " path=" << result.path << '\n';
        } catch (const std::exception& error) {
            csv << backend << ',' << api << ',' << trial << ",,,\"" << error.what() << "\"\n";
            std::cerr << backend << ' ' << api << ": " << error.what() << '\n'; failed = true; break;
        }
        csv.flush();
    }
    return failed ? 1 : 0;
}
