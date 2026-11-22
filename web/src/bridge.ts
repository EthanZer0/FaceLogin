type Reply = {
  event?: string;
  id: number;
  ok: boolean;
  data?: unknown;
  error?: string;
  visible?: boolean;
};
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
const sessionListeners = new Set<() => void>();
const visibilityListeners = new Set<(visible: boolean) => void>();
let consoleVisible = true;
export function onConsoleVisibility(listener: (visible: boolean) => void) {
  visibilityListeners.add(listener);
  listener(consoleVisible);
  return () => visibilityListeners.delete(listener);
}
export function onSessionInvalidated(listener: () => void) {
  sessionListeners.add(listener);
  return () => {
    sessionListeners.delete(listener);
  };
}
window.chrome?.webview.addEventListener("message", (event) => {
  const reply = event.data;
  if (reply.event === "consoleVisibility") {
    consoleVisible = reply.visible !== false;
    visibilityListeners.forEach((listener) => listener(consoleVisible));
    return;
  }
  if (reply.event === "sessionInvalidated") {
    sessionListeners.forEach((listener) => listener());
    return;
  }
  const operation = pending.get(reply.id);
  if (!operation) return;
  clearTimeout(operation.timer);
  pending.delete(reply.id);
  if (reply.ok) operation.resolve(reply.data);
  else operation.reject(new Error(reply.error || "request.failed"));
});
function send<T = any>(action: string, body: unknown = {}): Promise<T> {
  if (!window.chrome?.webview)
    return Promise.reject(new Error("console.nativeRequired"));
  const id = ++sequence;
  return new Promise((resolve, reject) => {
    const timer = setTimeout(
      () => {
        pending.delete(id);
        reject(new Error("ipc.timeout"));
      },
      action === "diagnosticsSnapshot"
        ? 8000
        : ["recover", "deploy", "importModel"].includes(action)
          ? 300000
          : 45000,
    );
    pending.set(id, { resolve, reject, timer });
    window.chrome!.webview.postMessage({ id, action, body });
  });
}

export function diagnosticsSnapshot<T>() {
  return send<T>("diagnosticsSnapshot");
}

export function windowCommand(action: "windowMinimize" | "windowClose") {
  window.chrome?.webview?.postMessage({ action });
}

let requests: Promise<unknown> = Promise.resolve();
export function call<T = any>(
  action: string,
  body: unknown = {},
  dispatched?: () => void,
): Promise<T> {
  const result = requests.then(() => {
    dispatched?.();
    return send<T>(action, body);
  });
  requests = result.then(
    () => undefined,
    () => undefined,
  );
  return result;
}
