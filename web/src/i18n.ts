import zh from "../../locales/zh-CN.json";
import en from "../../locales/en-US.json";
import ko from "../../locales/ko-KR.json";
export const languages = { "zh-CN": zh, "en-US": en, "ko-KR": ko };
export function translate(language: string, key: string): string {
  const catalog = languages[language as keyof typeof languages] || en;
  const base = key.split(":")[0];
  return (
    (catalog as Record<string, string>)[key] ||
    (catalog as Record<string, string>)[base] ||
    (en as Record<string, string>)[key] ||
    key
  );
}
