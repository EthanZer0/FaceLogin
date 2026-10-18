type Reply = { id: number; ok: boolean; data?: unknown; error?: string };
declare global {
  interface Window {
    chrome?: {
      webview: {
        postMessage(value: unknown): void;
        addEventListener(
          event: string,
          handler: (event: { data: Reply }) => void,
        ): void;
      };
    };
  }
}
const pending = new Map<
  number,
  {
    resolve: (data: any) => void;
    reject: (reason: Error) => void;
    timer: ReturnType<typeof setTimeout>;
  }
>();
let sequence = 0;
window.chrome?.webview.addEventListener("message", (event) => {
  const reply = event.data;
  const operation = pending.get(reply.id);
  if (!operation) return;
  clearTimeout(operation.timer);
  pending.delete(reply.id);
  if (reply.ok) operation.resolve(reply.data);
  else operation.reject(new Error(reply.error || "request.failed"));
});
export function call<T = any>(action: string, body: unknown = {}): Promise<T> {
  if (!window.chrome?.webview)
    return Promise.reject(new Error("console.nativeRequired"));
  const id = ++sequence;
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      pending.delete(id);
      reject(new Error("ipc.timeout"));
    }, 45000);
    pending.set(id, { resolve, reject, timer });
    window.chrome!.webview.postMessage({ id, action, body });
  });
}
