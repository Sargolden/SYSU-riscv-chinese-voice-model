#pragma once

#include <string>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <thread>
#include <atomic>
#include "sherpa-onnx/c-api/c-api.h"

// 前向声明
class AudioDevice;

// ============================================================
// TTSContext：TTS 引擎封装（同步接口，保持向后兼容）
// ============================================================

class TTSContext {
public:
    TTSContext();
    ~TTSContext();

    // 加载模型（传入解压后的模型文件夹路径）
    bool load_model(const std::string& model_dir);

    // 将文本合成为音频浮点数数组
    std::vector<float> synthesize(const std::string& text);

private:
    const SherpaOnnxOfflineTts* tts = nullptr;
};

// ============================================================
// TTSPipeline：LLM-TTS 流水线并行化
// ============================================================

/**
 * @brief LLM-TTS 流水线并行化管道
 *
 * 架构：生产者-消费者模式
 *
 *   LLM 回调 ──→ [句子队列] ──→ TTS 线程 ──→ audio_dev.queueAudio() ──→ 播放
 *
 * - LLM 回调中按标点分句，将完整句子推入句子队列（非阻塞）
 * - TTS 工作线程从队列取句子，合成后直接调用 audio_dev.queueAudio()
 * - 播放设备的环形缓冲区就是音频队列，无需额外缓冲
 *
 * 相比原始同步调用 tts.synthesize() 的优势：
 * - LLM 生成不会被 TTS 合成阻塞
 * - 第一句话合成完就开始播放，不用等 LLM 全部生成完
 */
class TTSPipeline {
public:
    TTSPipeline();
    ~TTSPipeline();

    /**
     * @brief 初始化 TTS 引擎（内部创建 TTSContext 并加载模型）
     * @param model_dir 模型目录路径
     * @return true 加载成功
     */
    bool init(const std::string& model_dir);

    /**
     * @brief 启动流水线
     * @param audio_dev 音频设备引用（TTS 线程通过它直接喂音频）
     *
     * 在 LLM generate_response 之前调用。
     */
    void start(AudioDevice& audio_dev);

    /**
     * @brief 向流水线推入一个句子（非阻塞）
     *
     * 由 LLM on_token 回调调用。当句子缓冲区遇到标点时，
     * 将完整句子推入队列。如果队列满则阻塞等待。
     *
     * @param sentence 完整的句子（含标点）
     */
    void pushSentence(const std::string& sentence);

    /**
     * @brief 推送剩余句子并等待 TTS 线程全部处理完毕（阻塞）
     *
     * 在 LLM generate_response 返回后调用。
     * 推入 END_MARKER 并 join TTS 线程。
     */
    void finish();

    /**
     * @brief 强制停止流水线（用于打断场景）
     *
     * 停止 TTS 线程，清空队列。不等待未完成的合成。
     */
    void stop();

private:
    // 内部持有 TTSContext 实例
    TTSContext tts_ctx_;

    // 音频设备指针（TTS 线程通过它直接喂音频到播放环形缓冲区）
    AudioDevice* audio_dev_ = nullptr;

    // 句子队列（LLM 回调 → TTS 线程）
    std::queue<std::string> sentence_queue_;
    std::mutex sentence_mtx_;
    std::condition_variable sentence_cv_;
    static constexpr int MAX_SENTENCE_QUEUE_SIZE = 8;

    // TTS 工作线程
    std::thread tts_thread_;
    std::atomic<bool> running_{false};

    // 结束标记
    static constexpr const char* END_MARKER = "__PIPELINE_END__";

    /// TTS 工作线程入口
    void ttsWorker();
};
