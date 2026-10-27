import { watch, type Ref } from "vue";

export function useAutoDismiss(
  message: Ref<string>,
  isError: Ref<boolean>,
  dismiss: () => void,
) {
  let timer: ReturnType<typeof setTimeout> | undefined;
  let remaining = 0,
    deadline = 0,
    hovered = false;
  function clear() {
    clearTimeout(timer);
    timer = undefined;
  }
  function schedule() {
    clear();
    if (!message.value || hovered) return;
    deadline = Date.now() + remaining;
    timer = setTimeout(() => {
      timer = undefined;
      dismiss();
    }, remaining);
  }
  const stop = watch(
    [message, isError],
    () => {
      clear();
      if (!message.value) {
        remaining = 0;
        hovered = false;
        return;
      }
      remaining = isError.value ? 8000 : 4000;
      schedule();
    },
    { flush: "sync", immediate: true },
  );
  function setHovered(value: boolean) {
    if (hovered === value) return;
    hovered = value;
    if (value) {
      if (timer) remaining = Math.max(0, deadline - Date.now());
      clear();
    } else schedule();
  }
  function dispose() {
    clear();
    stop();
  }
  return { setHovered, dispose };
}
