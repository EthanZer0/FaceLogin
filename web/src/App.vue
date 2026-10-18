<script setup lang="ts">
import { ref, onMounted, watch, onUnmounted } from "vue";
import { call } from "./bridge";
import { translate } from "./i18n";
const language = ref(
  navigator.language.startsWith("zh")
    ? "zh-CN"
    : navigator.language.startsWith("ko")
      ? "ko-KR"
      : "en-US",
);
const savedLanguage = localStorage.getItem("facelogin.language");
if (savedLanguage && ["zh-CN", "en-US", "ko-KR"].includes(savedLanguage))
  language.value = savedLanguage;
watch(language, (value) => localStorage.setItem("facelogin.language", value));
const t = (key: string) => translate(language.value, key);
const page = ref("faces"),
  busy = ref(false),
  error = ref(""),
  notice = ref(""),
  health = ref<any>(null),
  faces = ref<any[]>([]),
  settings = ref<any>({
    language: "auto",
    model: "buffalo_l",
    camera: "",
    rotation: 0,
    liveness: "none",
    coldBootAuto: true,
  });
const capture = ref<any>(null),
  label = ref(""),
  model = ref("buffalo_l"),
  diagnostics = ref("");
const preview = ref("");
watch(capture, (value) => {
  if (preview.value) URL.revokeObjectURL(preview.value);
  preview.value = value?.preview
    ? URL.createObjectURL(
        new Blob([new Uint8Array(value.preview)], { type: "image/jpeg" }),
      )
    : "";
});
onUnmounted(() => {
  if (preview.value) URL.revokeObjectURL(preview.value);
});
async function run(task: () => Promise<void>) {
  if (busy.value) return;
  busy.value = true;
  error.value = "";
  notice.value = "";
  try {
    await task();
  } catch (e) {
    error.value = t((e as Error).message);
  } finally {
    busy.value = false;
  }
}
async function refresh() {
  health.value = await call("health");
  const response = await call("faces");
  faces.value = response.faces;
  settings.value = response.settings;
  model.value = settings.value.model;
}
onMounted(() => run(refresh));
async function commit() {
  await call("commit", {
    nonce: capture.value.nonce,
    label: label.value || t("face.default"),
  });
  capture.value = null;
  label.value = "";
  await refresh();
  notice.value = t("status.saved");
}
async function exportDiagnostics() {
  const data = await call("diagnostics");
  diagnostics.value = JSON.stringify(data, null, 2);
  const safe = {
    ...data,
    identity: { kind: data.identity?.kind, verified: data.identity?.verified },
    cameras: data.cameras?.map((camera: any) => ({ name: camera.name })),
  };
  const blob = new Blob([JSON.stringify(safe, null, 2)], {
    type: "application/json",
  });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = "FaceLogin3-diagnostics.json";
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
</script>
<template>
  <div class="shell">
    <aside>
      <div class="brand">
        <span class="logo">F</span>
        <div>FaceLogin <small>3.0</small></div>
      </div>
      <p class="caption">{{ t("app.tagline") }}</p>
      <nav>
        <button
          v-for="item in ['faces', 'settings', 'diagnostics']"
          :class="{ active: page === item }"
          @click="page = item"
        >
          {{ t("nav." + item) }}
        </button>
      </nav>
      <div class="sidebar-bottom">
        <label
          >{{ t("settings.language")
          }}<select v-model="language">
            <option value="zh-CN">简体中文</option>
            <option value="en-US">English</option>
            <option value="ko-KR">한국어</option>
          </select></label
        >
        <p>{{ t("privacy.local") }}</p>
      </div>
    </aside>
    <main>
      <header>
        <div>
          <p class="eyebrow">FACELOGIN / {{ t("nav." + page) }}</p>
          <h1>{{ t("nav." + page) }}</h1>
        </div>
        <button :disabled="busy" @click="run(refresh)">
          {{ t("action.refresh") }}
        </button>
      </header>
      <div v-if="error" class="alert error" role="alert">{{ error }}</div>
      <div v-if="notice" class="alert success" role="status">{{ notice }}</div>
      <div v-if="busy" class="alert" role="status">
        {{ t("status.working") }}
      </div>
      <section v-if="page === 'faces'">
        <div class="card status-card">
          <div>
            <span class="badge" :class="{ ready: health?.modelReady }">{{
              t(health?.modelReady ? "status.ready" : "status.notReady")
            }}</span>
            <h2>{{ health?.identity?.qualified || t("account.current") }}</h2>
            <p>{{ t("model.active") }}: {{ health?.model || "buffalo_l" }}</p>
          </div>
          <button
            class="primary"
            :disabled="busy || !health?.modelReady"
            @click="
              run(async () => {
                capture = await call('capture');
              })
            "
          >
            + {{ t("action.enroll") }}
          </button>
        </div>
        <div class="callout">{{ t("enrollment.guidance") }}</div>
        <div v-if="capture" class="card capture">
          <h2>{{ t("enrollment.confirm") }}</h2>
          <img
            v-if="preview"
            :src="preview"
            :alt="t('enrollment.preview')"
          /><label
            >{{ t("face.label") }}<input v-model="label" maxlength="80"
          /></label>
          <div class="actions">
            <button :disabled="busy" @click="capture = null">
              {{ t("action.cancel") }}</button
            ><button class="primary" :disabled="busy" @click="run(commit)">
              {{ t("action.verifySave") }}
            </button>
          </div>
        </div>
        <div class="section-heading">
          <h2>{{ t("face.saved") }}</h2>
          <span>{{ faces.length }} / 10</span>
        </div>
        <div v-if="!faces.length" class="empty card">{{ t("face.empty") }}</div>
        <div v-for="face in faces" :key="face.id" class="card face-row">
          <div>
            <h3>{{ face.label }}</h3>
            <p>
              {{ t(face.compatible ? "face.compatible" : "face.reenroll") }}
            </p>
          </div>
          <button
            :disabled="busy"
            @click="
              run(async () => {
                await call('delete', { id: face.id });
                await refresh();
              })
            "
          >
            {{ t("action.delete") }}
          </button>
        </div>
        <button
          :disabled="busy"
          @click="
            run(async () => {
              await call('password');
              notice = t('status.saved');
            })
          "
        >
          {{ t("action.updatePassword") }}
        </button>
      </section>
      <section v-else-if="page === 'settings'">
        <div class="callout">{{ t("settings.admin") }}</div>
        <div class="card">
          <h2>{{ t("model.title") }}</h2>
          <p>{{ t("model.description") }}</p>
          <label
            >{{ t("model.select")
            }}<select v-model="model">
              <option value="buffalo_l">buffalo_l · ResNet50</option>
              <option value="antelopev2">antelopev2 · ResNet100</option>
            </select></label
          >
          <p class="muted">{{ t("model.switchWarning") }}</p>
          <button
            :disabled="busy"
            @click="
              run(async () => {
                await call('activate', { model });
                await refresh();
                notice = t('status.saved');
              })
            "
          >
            {{ t("action.activate") }}
          </button>
        </div>
        <div class="card">
          <h2>{{ t("settings.camera") }}</h2>
          <label
            >{{ t("camera.id")
            }}<input
              v-model="settings.camera"
              :placeholder="t('camera.default')" /></label
          ><label
            >{{ t("camera.rotation")
            }}<select v-model="settings.rotation">
              <option v-for="angle in [0, 90, 180, 270]" :value="angle">
                {{ angle }}°
              </option>
            </select></label
          >
        </div>
        <div class="card">
          <h2>{{ t("liveness.title") }}</h2>
          <select v-model="settings.liveness">
            <option value="none">{{ t("liveness.none") }}</option>
            <option value="antispoof">{{ t("liveness.antispoof") }}</option>
            <option value="blink">{{ t("liveness.blink") }}</option>
          </select>
          <p>{{ t("liveness.notice") }}</p>
        </div>
        <div class="card">
          <label
            ><input type="checkbox" v-model="settings.coldBootAuto" />{{
              t("settings.coldBootAuto")
            }}</label
          >
        </div>
        <div class="actions">
          <button
            :disabled="busy"
            @click="
              run(async () => {
                await call('admin');
              })
            "
          >
            {{ t("action.admin") }}</button
          ><button
            class="primary"
            :disabled="busy"
            @click="
              run(async () => {
                await call('settings', settings);
                notice = t('status.saved');
              })
            "
          >
            {{ t("action.save") }}
          </button>
        </div>
      </section>
      <section v-else>
        <div class="card">
          <h2>{{ t("diagnostics.title") }}</h2>
          <p>{{ t("diagnostics.description") }}</p>
          <button :disabled="busy" @click="run(exportDiagnostics)">
            {{ t("action.export") }}
          </button>
          <pre v-if="diagnostics">{{ diagnostics }}</pre>
        </div>
        <div class="card">
          <h2>{{ t("recovery.title") }}</h2>
          <p>{{ t("recovery.description") }}</p>
          <code>FaceLoginDeploy.exe recover</code>
        </div>
      </section>
      <footer>{{ t("privacy.noPhotos") }}</footer>
    </main>
  </div>
</template>
