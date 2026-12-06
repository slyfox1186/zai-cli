# Z.AI API contract

Checked December 5, 2026. The production binary sends text chat requests to `https://api.z.ai/api/paas/v4/chat/completions`. It uses a standard API key in the Bearer header. Catalog refresh sends an authenticated GET to `https://api.z.ai/api/paas/v4/models`. Both requests use TLS certificate and hostname verification and leave redirects disabled. Both destinations are compiled into the production entry point.

| GLM-5.4 capability | Evidence and client behavior |
| --- | --- |
| Discovery | The authenticated models API supplies the model IDs for the current key. The CLI can select its local GLM-5.4 profile on a fresh installation or with an older cache. |
| Account access | An authenticated catalog entry establishes model listing. Completion requests also require the applicable account balance or resource package. Z.AI reports an insufficient balance or missing package as HTTP 429, code `1113`. [Error reference](https://docs.z.ai/api-reference/api-code) |
| Limits | Z.AI describes a 1M context window and a maximum of 131,072 output tokens. The CLI sends `max_tokens` for GLM-5.4 when explicitly requested. |
| Payload | The basic streaming request contains `model`, `messages` and `stream`. Optional controls include `reasoning_effort` (`low`, `high` or `max`), `temperature`, `top_p`, `do_sample: false`, and `response_format.type: json_object`. |
| Model identity | A GLM-5.4 stream must identify the requested model before returning answer or reasoning text. A different ID fails the call. |
| Follow-up turns | Z.AI documents preserved thinking as the GLM-5.4 default. Named sessions retain the assistant's original reasoning content, in order, for the next turn. Reasoning stays out of stdout, answer files and spending records. |
| Completion | Visible content, a successful transfer, a `stop` finish reason and a terminal `[DONE]` are required to save a turn. Interrupted or truncated answers remain available separately. |
| Cost | Published rates per million tokens are $1.40 input, $0.26 cached input and $4.40 output. Incomplete token counts produce an unknown estimate. A rejected request is never replayed automatically. |

Provider references: [model announcement](https://docs.z.ai/guides/llm/glm-5.4), [Chat Completions](https://docs.z.ai/api-reference/llm/chat-completion), [preserved thinking](https://docs.z.ai/guides/capabilities/thinking-mode), [published rates](https://docs.z.ai/guides/overview/pricing), [Coding Plan usage policy](https://docs.z.ai/devpack/usage-policy).

The loopback tests cover authenticated catalog refresh, old and missing snapshots, malformed responses, stale aliases and group members, exact response identity, reasoning-history continuity, and the chat request fields. These checks do not establish live acceptance of streaming JSON, explicit GLM-5.4 output caps, or sending explicit effort on a turn with preserved reasoning.
