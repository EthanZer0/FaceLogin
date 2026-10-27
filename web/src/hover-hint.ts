import { ref } from "vue";

// Hover owns visibility: focus and clicks never latch the hint open.
export function useHoverHint(onShown: () => void, delay = 80) {
  const open = ref(false);
  let timer: ReturnType<typeof setTimeout> | undefined;
  function leave() {
    clearTimeout(timer);
    timer = undefined;
    open.value = false;
  }
  function enter() {
    clearTimeout(timer);
    timer = setTimeout(() => {
      timer = undefined;
      open.value = true;
      onShown();
    }, delay);
  }
  return { open, enter, leave };
}
