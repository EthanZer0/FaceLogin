<script setup lang="ts">
import {
  ref,
  computed,
  nextTick,
  onMounted,
  onBeforeUnmount,
  useId,
  watch,
} from "vue";
import UiIcon from "./UiIcon.vue";
import {
  nextEnabled,
  matchChoice,
  placePopup,
  type Choice,
  type ChoiceValue,
} from "../controls";
const props = defineProps<{
  modelValue: ChoiceValue;
  options: Choice[];
  disabled?: boolean;
  invalid?: boolean;
  label: string;
  id?: string;
}>();
const emit = defineEmits<{ "update:modelValue": [value: ChoiceValue] }>();
const uid = useId(),
  trigger = ref<HTMLButtonElement>(),
  list = ref<HTMLElement>(),
  open = ref(false),
  active = ref(-1);
const position = ref({
  left: "0px",
  top: "0px",
  width: "0px",
  maxHeight: "240px",
});
const selected = computed(() =>
  props.options.findIndex((o) => o.value === props.modelValue),
);
const popupId = "select-" + uid;
let search = "",
  lastKey = 0;
function locate() {
  if (!trigger.value) return;
  const rect = trigger.value.getBoundingClientRect();
  if (rect.bottom <= 0 || rect.top >= innerHeight) {
    close();
    return;
  }
  const box = placePopup(
    rect,
    Math.max(rect.width, 180),
    Math.min(288, props.options.length * 40 + 8),
    { width: innerWidth, height: innerHeight },
  );
  position.value = {
    left: box.left + "px",
    top: box.top + "px",
    width: box.width + "px",
    maxHeight: box.maxHeight + "px",
  };
}
async function show() {
  if (props.disabled) return;
  active.value =
    selected.value >= 0 && !props.options[selected.value].disabled
      ? selected.value
      : nextEnabled(props.options, -1, 1);
  open.value = true;
  locate();
  await nextTick();
  reveal();
}
function close(restore = false) {
  open.value = false;
  search = "";
  if (restore) trigger.value?.focus();
}
function reveal() {
  list.value
    ?.querySelector<HTMLElement>('[data-active="true"]')
    ?.scrollIntoView({ block: "nearest" });
}
function choose(index: number) {
  const item = props.options[index];
  if (!item || item.disabled) return;
  emit("update:modelValue", item.value);
  close(true);
}
async function key(event: KeyboardEvent) {
  if (props.disabled) return;
  if (event.key === "Tab") {
    close();
    return;
  }
  if (event.key === "Escape" && open.value) {
    event.preventDefault();
    event.stopPropagation();
    close(true);
    return;
  }
  if (
    ["ArrowDown", "ArrowUp", "Home", "End", "Enter", " "].includes(event.key)
  ) {
    event.preventDefault();
    if (!open.value) {
      await show();
      if (["Enter", " "].includes(event.key)) return;
    } else if (["Enter", " "].includes(event.key)) {
      choose(active.value);
      return;
    }
    if (event.key === "Home") active.value = nextEnabled(props.options, -1, 1);
    else if (event.key === "End")
      active.value = nextEnabled(props.options, 0, -1);
    else
      active.value = nextEnabled(
        props.options,
        active.value,
        event.key === "ArrowUp" ? -1 : 1,
      );
    await nextTick();
    reveal();
    return;
  }
  if (
    event.key.length === 1 &&
    !event.ctrlKey &&
    !event.metaKey &&
    !event.altKey
  ) {
    event.preventDefault();
    if (!open.value) await show();
    const now = Date.now();
    search = now - lastKey > 700 ? event.key : search + event.key;
    lastKey = now;
    let index = matchChoice(props.options, search, active.value);
    if (index < 0) {
      search = event.key;
      index = matchChoice(props.options, search, active.value);
    }
    if (index >= 0) {
      active.value = index;
      await nextTick();
      reveal();
    }
  }
}
function outside(event: PointerEvent) {
  if (
    !trigger.value?.contains(event.target as Node) &&
    !list.value?.contains(event.target as Node)
  )
    close();
}
watch(
  () => props.disabled,
  (value) => {
    if (value) close();
  },
);
watch(
  () => props.options,
  () => {
    if (open.value) {
      close();
    }
  },
  { deep: true },
);
onMounted(() => {
  document.addEventListener("pointerdown", outside);
  window.addEventListener("resize", locate);
  document.addEventListener("scroll", locate, true);
});
onBeforeUnmount(() => {
  document.removeEventListener("pointerdown", outside);
  window.removeEventListener("resize", locate);
  document.removeEventListener("scroll", locate, true);
});
</script>
<template>
  <button
    ref="trigger"
    :id="id"
    type="button"
    class="ui-select"
    :class="{ expanded: open, invalid }"
    role="combobox"
    aria-haspopup="listbox"
    :aria-label="label"
    :aria-expanded="open"
    :aria-controls="open ? popupId : undefined"
    :aria-activedescendant="
      open && active >= 0 ? popupId + '-' + active : undefined
    "
    :disabled="disabled"
    @click="open ? close() : show()"
    @keydown="key"
  >
    <span>{{ options[selected]?.label || String(modelValue) }}</span
    ><UiIcon name="chevron" :size="16" />
  </button>
  <Teleport to="body"
    ><Transition name="popover"
      ><div
        v-if="open"
        :id="popupId"
        ref="list"
        class="select-popup"
        role="listbox"
        :aria-label="label"
        :style="position"
      >
        <div
          v-for="(option, index) in options"
          :id="popupId + '-' + index"
          :key="option.value"
          role="option"
          :aria-selected="option.value === modelValue"
          :aria-disabled="option.disabled || undefined"
          :data-active="index === active"
          class="select-option"
          :class="{
            selected: option.value === modelValue,
            disabled: option.disabled,
          }"
          @pointermove="active = index"
          @pointerdown.prevent
          @click="choose(index)"
        >
          <span>{{ option.label }}</span
          ><UiIcon v-if="option.value === modelValue" name="check" :size="16" />
        </div></div></Transition
  ></Teleport>
</template>
