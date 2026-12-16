// Prism has no C++ here: it is C with more keywords.
Prism.languages.cpp = Prism.languages.extend('c', {
  keyword: /\b(?:auto|bool|break|case|char|class|const|constexpr|continue|default|delete|do|double|else|enum|explicit|false|float|for|if|inline|int|long|namespace|new|nullptr|operator|private|public|return|short|signed|sizeof|static|static_assert|static_cast|struct|switch|template|this|true|typename|unsigned|using|virtual|void|while)\b/
})

window.onload = function() {
  var blocks = document.querySelectorAll('pre.snippet')
  blocks.forEach((element) => {
    var lang = 'lua'
    var input_lang = element.getAttribute('data-lang')
    if(input_lang) lang = input_lang
    var code = document.createElement('code');
    code.setAttribute('class', ' language-'+lang);
    code.innerHTML = element.innerHTML;
    element.innerHTML = '';
    element.append(code)
  });
  Prism.highlightAll();
}
