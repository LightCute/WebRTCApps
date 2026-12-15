// rkllm_stream: RKLLM 本地推理 helper（stdin 协议，逐 token 输出）。
//
// 协议（stdout）：
//   REQ <id> <len> <max_new>          （Python -> helper，随后紧跟 len 字节 prompt）
//   D <id> <len>\n<bytes>             （token 文本块）
//   E <id>                            （本轮结束）
//   X <id>                            （本轮错误）
// 启动完成在 stderr 打印一行 READY。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <unistd.h>
#include <fcntl.h>

#include "rkllm.h"

namespace {

LLMHandle g_handle = nullptr;
int g_current_id = -1;
int g_out_fd = STDOUT_FILENO;

void WriteChunk(const char* text, size_t len) {
    if (len == 0) return;
    char header[64];
    int n = snprintf(header, sizeof(header), "D %d %zu\n", g_current_id, len);
    if (write(g_out_fd, header, n) < 0) return;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(g_out_fd, text + off, len - off);
        if (w <= 0) return;
        off += static_cast<size_t>(w);
    }
}

void OnResult(RKLLMResult* result, void* /*userdata*/, LLMCallState state) {
    if (state == RKLLM_RUN_NORMAL) {
        if (result != nullptr && result->text != nullptr) {
            WriteChunk(result->text, strlen(result->text));
        }
    } else if (state == RKLLM_RUN_FINISH) {
        char buf[32];
        int n = snprintf(buf, sizeof(buf), "E %d\n", g_current_id);
        if (write(g_out_fd, buf, n) < 0) return;
    } else if (state == RKLLM_RUN_ERROR) {
        char buf[32];
        int n = snprintf(buf, sizeof(buf), "X %d\n", g_current_id);
        if (write(g_out_fd, buf, n) < 0) return;
    }
}

bool ReadLineFd(std::string* out) {
    out->clear();
    char c = 0;
    while (true) {
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n <= 0) return !out->empty();
        if (c == '\n') return true;
        out->push_back(c);
    }
}

std::string ReadExact(size_t len) {
    std::string out;
    out.resize(len);
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(STDIN_FILENO, &out[off], len - off);
        if (n <= 0) return std::string();
        off += static_cast<size_t>(n);
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    std::string model;
    int max_context = 2048;
    int max_new = 256;
    float temperature = 0.7f;
    float top_p = 0.9f;
    int top_k = 40;
    float repeat_penalty = 1.1f;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            return (i + 1 < argc) ? argv[++i] : std::string();
        };
        if (a == "--model") model = next();
        else if (a == "--max_context") max_context = std::atoi(next().c_str());
        else if (a == "--max_new") max_new = std::atoi(next().c_str());
        else if (a == "--temperature") temperature = std::atof(next().c_str());
        else if (a == "--top_p") top_p = std::atof(next().c_str());
        else if (a == "--top_k") top_k = std::atoi(next().c_str());
        else if (a == "--repeat_penalty") repeat_penalty = std::atof(next().c_str());
    }
    if (model.empty()) {
        std::fprintf(stderr, "usage: rkllm_stream --model <path> [--max_context N]\n");
        return 2;
    }

    RKLLMParam param = rkllm_createDefaultParam();
    param.model_path = model.c_str();
    param.max_context_len = max_context;
    param.max_new_tokens = max_new;
    param.top_k = top_k;
    param.top_p = top_p;
    param.temperature = temperature;
    param.repeat_penalty = repeat_penalty;
    param.skip_special_token = true;
    param.extend_param.base_domain_id = 0;

    // RKLLM 库会把日志打到 stdout：协议 fd 单独保留，stdout 改指 stderr。
    g_out_fd = dup(STDOUT_FILENO);
    if (g_out_fd < 0) g_out_fd = STDOUT_FILENO;
    int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) { dup2(devnull, STDOUT_FILENO); close(devnull); }
    std::fprintf(stderr, "loading %s ...\n", model.c_str());
    if (rkllm_init(&g_handle, &param, OnResult) != 0) {
        std::fprintf(stderr, "rkllm_init failed\n");
        return 1;
    }
    std::fprintf(stderr, "READY\n");
    std::fflush(stderr);
    // READY 之后把 stderr 也丢弃，避免库日志写满管道把推理卡死。
    {
        int devnull2 = open("/dev/null", O_WRONLY);
        if (devnull2 >= 0) { dup2(devnull2, STDERR_FILENO); close(devnull2); }
    }

    std::string line;
    while (ReadLineFd(&line)) {
        int id = -1;
        size_t len = 0;
        int req_max_new = max_new;
        if (sscanf(line.c_str(), "REQ %d %zu %d", &id, &len, &req_max_new) < 2) {
            continue;
        }
        std::string prompt = ReadExact(len);
        if (prompt.size() != len) break;
        g_current_id = id;
        RKLLMInput input;
        memset(&input, 0, sizeof(input));
        input.input_type = RKLLM_INPUT_PROMPT;
        input.prompt_input = const_cast<char*>(prompt.c_str());
        RKLLMInferParam infer;
        memset(&infer, 0, sizeof(infer));
        infer.mode = RKLLM_INFER_GENERATE;
        rkllm_run(g_handle, &input, &infer, nullptr);
    }
    rkllm_destroy(g_handle);
    g_handle = nullptr;
    return 0;
}
