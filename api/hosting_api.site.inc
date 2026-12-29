<?php
/**
 * @file
 * Making and changing a site through the panel interface.
 *
 * All of it goes through the panel's own site form, built and submitted as the
 * person: what the form does not offer that person is refused by its name, and
 * what the form checks is checked by the form. This file only translates.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.read');
module_load_include('inc', 'hosting_api', 'hosting_api.client');

/**
 * What a caller may send for a site, and where the site form has it.
 *
 * Keyed by the field's name, a dot between an object and what is in it:
 * - the name of the form's control, as form_set_error() writes it.
 * - what it takes: text, number, list, or the words it knows and what each
 *   is on the form.
 * - what null means on the form, where null is a value.
 *
 * Whatever else a site has is neither taken nor given.
 */
function hosting_api_site_fields() {
  return array(
    'title' => array('title', 'text'),
    'client' => array('client', 'number'),
    'profile' => array('profile', 'number'),
    'platform' => array('platform', 'number'),
    'language' => array('site_language', 'text'),
    'db_server' => array('db_server', 'number'),
    'aliases' => array('aliases', 'list'),
    'redirection' => array('redirection', 'text', '0'),
    'cron_interval' => array('cron_interval', 'number'),
    'basic_auth.username' => array('http_basic_auth_username', 'text'),
    'basic_auth.password' => array('http_basic_auth_password', 'text'),
    'basic_auth.message' => array('http_basic_auth_message', 'text'),
    'ssl.encryption' => array('ssl_enabled', array('disabled' => 0, 'enabled' => 1, 'required' => 2)),
    // Without a certificate of the client's: a new one, by the name below.
    'ssl.certificate' => array('ssl_key', 'number', 'NULL'),
    'ssl.new_certificate' => array('ssl_key_new', 'text'),
    'git.repository' => array('git][repo_url', 'text'),
    'git.reference' => array('git][git_ref', 'text'),
    'git.pull' => array('git][pull_method', array('disabled' => 0, 'queue' => 1, 'webhook' => 2, 'manual' => 3)),
    // Once done it is not taken back: this is only ever TRUE.
    'git.close_old_webhook' => array('git][pull_old_end', 'yes'),
    // NULL for what the panel has as the usual, 0 for never.
    'civicrm.every' => array('civicrm_cron_interval', 'number', '0', array(0 => '-1')),
    'civicrm.key' => array('civicrm_sitekey', 'text'),
  );
}

/**
 * GET options/site: what this person may choose for a new site.
 *
 * The platforms are those of one profile and the languages those of both, as
 * on the form: without them in the query, of what the form would preselect.
 */
function hosting_api_site_options($request) {
  hosting_api_site_check_may_create();
  $sent = array();
  foreach (array('profile', 'platform') as $name) {
    $number = hosting_api_number($request['query'], $name);
    if ($number) {
      $sent[$name] = $number;
    }
  }
  $choices = hosting_api_site_choose($sent);
  $choices['platform'] = hosting_api_site_platforms($sent['profile'], $choices['platform']);
  $controls = hosting_api_site_form_controls(hosting_api_site_blank(), hosting_api_site_values($sent));
  $fields = array();
  foreach (hosting_api_site_offer($controls) as $name => $offer) {
    if (isset($choices[$name])) {
      // The form shows some a person may not use, and refuses them later.
      $offer['choices'] = array_values(array_filter($offer['choices'], function ($choice) use ($choices, $name) {
        return in_array($choice['value'], $choices[$name]);
      }));
    }
    $fields[$name] = $offer;
  }
  if (isset($fields['profile'])) {
    $fields['profile']['choices'] = hosting_api_site_tell_profiles($fields['profile']['choices']);
  }
  if (isset($fields['platform'])) {
    $fields['platform']['choices'] = hosting_api_site_tell_platforms($fields['platform']['choices']);
  }
  if (isset($fields['client'])) {
    $fields['client'] = hosting_api_site_clients();
  }
  if (isset($fields['redirection'])) {
    $fields['redirection'] = array('value' => NULL);
  }
  return array('fields' => $fields);
}

/**
 * POST sites: a new site. Its Install waits in the queue afterwards.
 */
function hosting_api_site_create($request) {
  hosting_api_site_check_may_create();
  $sent = hosting_api_site_sent($request['body']);
  if (!isset($sent['client'])) {
    $own = hosting_api_site_own_clients();
    if (count($own) > 1) {
      $names = array();
      foreach ($own as $client) {
        $names[] = $client['label'] . ' (' . $client['value'] . ')';
      }
      hosting_api_refuse('invalid', '', array('client' => 'Your account belongs to more than one client. Name one of them by its number: ' . implode(', ', $names) . '.'));
    }
  }
  hosting_api_site_choose($sent);
  try {
    $nid = hosting_api_site_submit(hosting_api_site_blank(), $sent);
  }
  catch (HostingApiRefusal $e) {
    throw $e;
  }
  catch (Exception $e) {
    // The panel refuses by an exception what its form cannot know: the name
    // belongs to something else in the panel, or to a site made this moment.
    $name = hosting_site_get_domain($sent['title']);
    if (db_query('SELECT nid FROM {hosting_context} WHERE name = :name', array(':name' => $name))->fetchField()) {
      hosting_api_refuse('name_taken', '', array('title' => hosting_api_site_taken('title', $name)));
    }
    throw $e;
  }
  return hosting_api_site_done($nid, 'install', FALSE);
}

/**
 * POST sites/<nid>: changes the fields that are sent and leaves the others.
 *
 * A Verify waits in the queue afterwards, as after every save of the form.
 */
function hosting_api_site_edit($request) {
  $nid = $request['args'][0];
  // As it is now: this call has waited for the others.
  entity_get_controller('node')->resetCache(array($nid));
  $site = hosting_api_node($nid, 'site');
  if (!node_access('update', $site)) {
    hosting_api_refuse('not_allowed');
  }
  if (hosting_api_is_panel($site)) {
    hosting_api_refuse('not_allowed', 'The panel\'s own site is not changed here.');
  }
  hosting_api_site_check_no_task($nid);
  $body = $request['body'];
  if (!isset($body['revision']) || !is_string($body['revision'])) {
    hosting_api_refuse('invalid', '', array('revision' => 'This field is needed: the revision of the site you have read.'));
  }
  if (!in_array($body['revision'], hosting_api_site_revisions($site), TRUE)) {
    hosting_api_refuse('changed', '', array(), hosting_api_site_editable($site));
  }
  unset($body['revision']);
  $sent = hosting_api_site_sent($body);
  $waiting = hosting_task_queued_nid($nid, 'verify');
  hosting_api_site_submit($site, $sent);
  $done = hosting_api_site_done($nid, 'verify', $waiting);
  // A task that has started since holds the site as it was and would put it
  // back: asked again as late as can be.
  hosting_api_site_check_no_task($nid);
  return $done;
}

/**
 * Whether the form for a new site opens for this person.
 */
function hosting_api_site_check_may_create() {
  if (!hosting_menu_access('site', 'site')) {
    hosting_api_refuse('not_allowed');
  }
}

/**
 * Refuses while a task works on the site.
 *
 * A save writes the site's whole row, its status and platform included, and so
 * does the task at its end. The panel's form does not ask this.
 */
function hosting_api_site_check_no_task($nid) {
  $running = db_query('SELECT t.nid FROM {hosting_task} t INNER JOIN {node} n ON n.vid = t.vid WHERE t.rid = :nid AND t.task_status = :running', array(
    ':nid' => $nid,
    ':running' => HOSTING_TASK_PROCESSING,
  ))->fetchField();
  if ($running) {
    hosting_api_refuse('task_running');
  }
}

/**
 * The node the form for a new site starts from, as Drupal's page makes it.
 */
function hosting_api_site_blank() {
  return (object) array(
    'uid' => $GLOBALS['user']->uid,
    'name' => $GLOBALS['user']->name,
    'type' => 'site',
    'language' => LANGUAGE_NONE,
  );
}

/**
 * What was sent, checked for its kind alone and flat: "basic_auth.message".
 */
function hosting_api_site_sent($body) {
  $known = hosting_api_site_fields();
  $sent = array();
  $unknown = array();
  $wrong = array();
  foreach ($body as $name => $value) {
    if (isset($known[$name])) {
      $sent[$name] = $value;
    }
    elseif ($name === 'basic_auth' && $value === NULL) {
      // The form takes the protection off when the user name is empty.
      $sent['basic_auth.username'] = '';
    }
    elseif (!is_array($value)) {
      $wrong[$name] = 'This has to be an object.';
    }
    else {
      foreach ($value as $part => $inner) {
        if (isset($known[$name . '.' . $part])) {
          $sent[$name . '.' . $part] = $inner;
        }
        else {
          $unknown[$name . '.' . $part] = 1;
        }
      }
    }
  }
  hosting_api_check_names($unknown, array());
  foreach ($sent as $name => $value) {
    $kind = $known[$name][1];
    if ($value === NULL && isset($known[$name][2])) {
      continue;
    }
    if (is_array($kind)) {
      $right = is_string($value) && isset($kind[$value]);
      $say = 'This has to be one of these words: ' . implode(', ', array_keys($kind)) . '.';
    }
    elseif ($kind === 'number') {
      $right = is_int($value) && $value >= 0;
      $say = 'This has to be a number.';
    }
    elseif ($kind === 'yes') {
      $right = $value === TRUE;
      $say = 'This can only be true.';
    }
    elseif ($kind === 'list') {
      // An empty text is no name, as on the form; "0" would be lost there.
      $right = is_array($value) && array_values($value) === $value && array_filter($value, 'is_string') === $value && !in_array('0', $value, TRUE);
      $say = 'This has to be a list of names.';
    }
    else {
      $right = is_string($value) && ($name !== 'civicrm.key' || trim($value) !== '');
      $say = $name === 'civicrm.key' ? 'The key is changed in the site, not here: CIVICRM_SITE_KEY in its civicrm.settings.php. The next Verify shows it here.' : 'This has to be a text.';
    }
    if (!$right) {
      $wrong[$name] = $say;
    }
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }
  return $sent;
}

/**
 * What was sent, as the form's own submit would send it.
 */
function hosting_api_site_values($sent, $site = NULL) {
  $known = hosting_api_site_fields();
  $values = array();
  foreach ($sent as $name => $value) {
    if ($value === NULL) {
      $value = $known[$name][2];
    }
    elseif (is_array($known[$name][1])) {
      $value = $known[$name][1][$value];
    }
    elseif ($name === 'client') {
      $value = hosting_api_site_client_value($value, $site);
    }
    elseif (is_int($value) && isset($known[$name][3][$value])) {
      $value = $known[$name][3][$value];
    }
    // A browser sends texts, and Drupal takes the number 0 for nothing chosen.
    drupal_array_set_nested_value($values, explode('][', $known[$name][0]), is_int($value) || $value === TRUE ? (string) $value : $value);
  }
  return $values;
}

/**
 * How the form is told a client, which it looks up by title before number.
 */
function hosting_api_site_client_value($nid, $site) {
  $site_nid = $site ? $site->nid : NULL;
  $client = hosting_client_for_site($nid, $site_nid);
  foreach ($client ? array((string) $client->nid, $client->title) : array() as $value) {
    $found = hosting_client_for_site($value, $site_nid);
    if ($found && $found->nid == $client->nid) {
      return $value;
    }
  }
  hosting_api_refuse('invalid', '', array('client' => hosting_api_plain(hosting_client_site_refusal())));
}

/**
 * Completes and checks the choices for a new site that hang on each other.
 *
 * Left out, each is what the form would preselect, or the first one this
 * person may use where that is closed to them. One that does not exist and
 * one that is not for this person get the same words, and the choices behind
 * it are not judged.
 *
 * @return array
 *   What this person may choose, keyed by field: profile, platform, language.
 */
function hosting_api_site_choose(&$sent) {
  $node = (object) array('type' => 'site');
  $node->profile = isset($sent['profile']) ? $sent['profile'] : hosting_get_default_profile();
  if (isset($sent['platform'])) {
    $node->platform = $sent['platform'];
    if (!isset($sent['profile'])) {
      // One this platform has: nobody who names the platform alone means one
      // it lacks. Of a platform that is closed to this person none is known.
      $there = hosting_site_available_options((object) array('type' => 'site'), $sent['platform']);
      if ($there['profile'] && !in_array($node->profile, $there['profile'])) {
        $node->profile = $there['profile'][0];
      }
    }
  }
  $offered = hosting_api_site_offered($node);
  if (!isset($sent['profile']) && $offered['profile'] && !in_array($node->profile, $offered['profile'])) {
    $node->profile = $offered['profile'][0];
    $offered = hosting_api_site_offered($node);
  }
  $choices = array(
    'profile' => $offered['profile'],
    'platform' => $offered['platform'],
    'language' => $offered['site_language'],
  );
  $sent += array('profile' => (int) $node->profile, 'platform' => $offered['platform'] ? (int) $offered['platform'][0] : 0);
  $say = array(
    'profile' => 'Choose an install profile you may use for a new site.',
    'platform' => 'Choose a platform that has this install profile and that you may use for a new site.',
    'language' => 'Choose a language this platform can install a site in.',
  );
  foreach ($choices as $name => $allowed) {
    if (isset($sent[$name]) && !in_array($sent[$name], $allowed)) {
      hosting_api_refuse('invalid', '', array($name => $say[$name]));
    }
  }
  return $choices;
}

/**
 * What the panel offers for a new site, without the platform it runs on.
 */
function hosting_api_site_offered($node) {
  $offered = hosting_site_available_options($node);
  $offered['platform'] = array_values(array_diff($offered['platform'], array_keys(hosting_panel_platforms())));
  return $offered;
}

/**
 * The platforms this person may choose for a new site of a profile.
 *
 * Drupal and Backdrop share a profile's name, and the panel checks a choice
 * against the platforms of one system: that of the platform chosen. Its form
 * shows those of both, and so does this list. One of each further system is
 * asked for as if it were chosen, and brings the others of that system; what
 * the panel keeps out of its lists stays out of this one.
 *
 * @param int $profile
 *   The profile.
 * @param array $platforms
 *   The platforms of the system already chosen.
 *
 * @return array
 *   The numbers of all of them.
 */
function hosting_api_site_platforms($profile, $platforms) {
  $account = user_load($GLOBALS['user']->uid);
  foreach (hosting_site_open_platforms(array_keys(hosting_get_profile_platforms($profile)), $account) as $nid) {
    if (!in_array($nid, $platforms)) {
      $offered = hosting_api_site_offered((object) array('type' => 'site', 'profile' => $profile, 'platform' => $nid));
      if (in_array($nid, $offered['platform'])) {
        $platforms = array_merge($platforms, array_diff($offered['platform'], $platforms));
      }
    }
  }
  return $platforms;
}

/**
 * Says of each profile offered which system it is of.
 *
 * NULL for one of several systems: which it is hangs on the platform then.
 */
function hosting_api_site_tell_profiles($choices) {
  $kinds = array();
  foreach ($choices as $choice) {
    $kinds[$choice['value']] = array();
  }
  if ($kinds) {
    $rows = db_query('SELECT DISTINCT i.package_id, i.rid FROM {hosting_package_instance} i INNER JOIN {hosting_platform} p ON p.nid = i.rid INNER JOIN {node} n ON n.vid = p.vid WHERE i.package_id IN (:profiles) AND p.status = :status', array(
      ':profiles' => array_keys($kinds),
      ':status' => HOSTING_PLATFORM_ENABLED,
    ))->fetchAll();
    $platforms = array();
    foreach ($rows as $row) {
      $platforms[$row->rid] = $row->rid;
    }
    $open = array_flip(hosting_site_open_platforms($platforms, user_load($GLOBALS['user']->uid)));
    foreach ($rows as $row) {
      if (isset($open[$row->rid])) {
        $kinds[$row->package_id][hosting_api_kind($row->rid)] = TRUE;
      }
    }
  }
  foreach ($choices as $i => $choice) {
    $found = $kinds[$choice['value']];
    $choices[$i]['kind'] = count($found) === 1 ? key($found) : NULL;
  }
  return $choices;
}

/**
 * Says of each platform offered its system, who built it and how many sites of
 * those this person may see are on it.
 */
function hosting_api_site_tell_platforms($choices) {
  module_load_include('inc', 'hosting_api', 'hosting_api.list');
  $nids = array();
  foreach ($choices as $choice) {
    $nids[] = $choice['value'];
  }
  if (!$nids) {
    return $choices;
  }
  $paths = db_query('SELECT p.nid, p.publish_path FROM {hosting_platform} p INNER JOIN {node} n ON n.vid = p.vid WHERE p.nid IN (:nids)', array(':nids' => $nids))->fetchAllKeyed();
  $query = hosting_api_sites_query()->condition('s.platform', $nids, 'IN')->fields('s', array('platform'))->groupBy('s.platform');
  $query->addExpression('COUNT(n.nid)', 'sites');
  $sites = user_access('view site') ? $query->execute()->fetchAllKeyed() : NULL;
  foreach ($choices as $i => $choice) {
    $nid = $choice['value'];
    $choices[$i] += array(
      'kind' => hosting_api_kind($nid),
      'place' => hosting_api_place(isset($paths[$nid]) ? $paths[$nid] : ''),
      'sites' => $sites === NULL ? NULL : (isset($sites[$nid]) ? (int) $sites[$nid] : 0),
    );
  }
  return $choices;
}

/**
 * Whose code a platform is: "own" of the account, or built by the host.
 */
function hosting_api_place($path) {
  return strpos($path, hosting_api_account_folder() . '/static/') === 0 ? 'own' : 'host';
}

/**
 * The clients this person belongs to, by number and title.
 *
 * An account of no client has the default one, as on the form.
 */
function hosting_api_site_own_clients() {
  $nids = array_keys(hosting_get_client_from_user($GLOBALS['user']->uid));
  return hosting_api_site_name_clients($nids ? $nids : array(HOSTING_DEFAULT_CLIENT));
}

/**
 * The clients this person may name for a site, and the one it has or gets.
 */
function hosting_api_site_clients($site = NULL) {
  $own = hosting_api_site_own_clients();
  $value = $site ? (int) $site->client : (count($own) === 1 ? $own[0]['value'] : NULL);
  if (user_access('administer clients')) {
    $choices = hosting_api_site_name_clients();
  }
  elseif ($site) {
    $nids = array_keys(hosting_get_client_from_user($GLOBALS['user']->uid));
    $choices = hosting_api_site_name_clients(array_merge($nids, array($site->client)));
  }
  else {
    $choices = $own;
  }
  return array('value' => $value, 'choices' => $choices);
}

/**
 * Clients as choices: all, or those of a list.
 */
function hosting_api_site_name_clients($nids = NULL) {
  $query = db_select('node', 'n')->fields('n', array('nid', 'title'))->condition('type', 'client')->orderBy('title')->orderBy('nid');
  if ($nids !== NULL) {
    $query->condition('nid', $nids, 'IN');
  }
  $choices = array();
  foreach ($query->execute() as $row) {
    $choices[] = array('value' => (int) $row->nid, 'label' => hosting_api_text($row->title));
  }
  return $choices;
}

/**
 * Builds the site form for this person and gives its controls. Nothing is sent.
 *
 * The steps of drupal_form_submit() up to where it would validate.
 *
 * @return array
 *   The controls that take a value from this person, keyed by the name
 *   form_set_error() knows them by. A control that is closed to the person,
 *   or shows a value nobody can change, is not among them.
 */
function hosting_api_site_form_controls($node, $values) {
  module_load_include('inc', 'node', 'node.pages');
  if (isset($node->nid)) {
    // The form loads every platform that has the chosen profile, for a list a
    // site that is there does not show. With none chosen it loads none.
    $values['profile'] = 0;
  }
  $state = array('programmed' => TRUE, 'programmed_bypass_access_check' => FALSE, 'values' => $values, 'input' => $values) + form_state_defaults();
  $state['build_info']['args'] = array(clone $node);
  $form = drupal_retrieve_form('site_node_form', $state);
  drupal_prepare_form('site_node_form', $form, $state);
  $form = form_builder('site_node_form', $form, $state);
  if (isset($form['#access']) && !$form['#access']) {
    // The panel closes the whole form to an account it wants a client for.
    $said = form_get_errors();
    hosting_api_refuse('not_allowed', $said ? hosting_api_plain(reset($said)) : '');
  }
  $controls = array();
  $open = array($form);
  while ($open) {
    $element = array_pop($open);
    foreach (element_children($element) as $key) {
      $child = $element[$key];
      $shut = (isset($child['#access']) && !$child['#access']) || !empty($child['#disabled']);
      if (!$shut && isset($child['#type']) && in_array($child['#type'], array('textfield', 'select', 'radios', 'checkbox'))) {
        $controls[implode('][', $child['#parents'])] = $child;
      }
      elseif (!$shut) {
        $open[] = $child;
      }
    }
  }
  // A look at the form is no submit: nothing is left behind of it.
  form_clear_error();
  drupal_get_messages();
  return $controls;
}

/**
 * The fields the form's controls stand for, each with its value and choices.
 */
function hosting_api_site_offer($controls) {
  $offer = array();
  foreach (hosting_api_site_fields() as $name => $field) {
    $control = $field[1] === 'list' ? $field[0] . '][0' : $field[0];
    if (!isset($controls[$control])) {
      continue;
    }
    $words = is_array($field[1]) ? array_flip($field[1]) : array();
    $numbers = $field[1] === 'number';
    $say = function ($value) use ($words, $numbers, $field) {
      if (isset($field[2]) && (string) $value === $field[2]) {
        return NULL;
      }
      if (isset($field[3]) && in_array((string) $value, $field[3], TRUE)) {
        return array_search((string) $value, $field[3], TRUE);
      }
      return $words ? (isset($words[$value]) ? $words[$value] : NULL) : ($numbers ? (int) $value : hosting_api_text($value));
    };
    $value = $controls[$control]['#value'];
    // FALSE is what a site without a redirection loads as.
    $offer[$name] = array('value' => strlen((string) $value) ? $say($value) : NULL);
    if ($field[1] === 'yes') {
      $offer[$name] = array('value' => (bool) $value);
    }
    if (isset($controls[$control]['#options'])) {
      $offer[$name]['choices'] = array();
      foreach ($controls[$control]['#options'] as $option => $label) {
        // The label alone, without the help some have below it.
        $label = hosting_api_plain(preg_replace('@<div\b.*$@s', '', $label));
        $offer[$name]['choices'][] = array('value' => $say($option), 'label' => trim($label));
      }
    }
  }
  if (isset($offer['aliases'])) {
    $offer['aliases'] = array('value' => array());
  }
  if (isset($offer['git.repository'])) {
    // An address with a login in it is not given, only that there is one.
    $address = (string) $offer['git.repository']['value'];
    $offer['git.repository'] = array('value' => $address !== '' ? hosting_api_git_address($address) : NULL, 'is_set' => $address !== '');
  }
  if (isset($offer['civicrm.key'])) {
    $offer['civicrm.key'] = array('value' => NULL, 'is_set' => $offer['civicrm.key']['value'] !== NULL);
  }
  if (isset($offer['basic_auth.password'])) {
    // Whether there is one, never which.
    $offer['basic_auth.password'] = array('value' => NULL, 'is_set' => $offer['basic_auth.password']['value'] !== NULL);
  }
  return $offer;
}

/**
 * The address of a repository, or NULL when there is a login in it.
 */
function hosting_api_git_address($address) {
  $told = hosting_api_address($address);
  return $told['hidden'] ? NULL : $address;
}

/**
 * What a person may change of a site, with the revision an edit sends back.
 */
function hosting_api_site_editable($site) {
  $fields = hosting_api_site_offer(hosting_api_site_form_controls($site, array()));
  if (isset($fields['aliases'])) {
    $fields['aliases']['value'] = hosting_api_site_aliases($site);
  }
  if (isset($fields['client'])) {
    $fields['client'] = hosting_api_site_clients($site);
  }
  return array('revision' => hosting_api_site_revision($site), 'fields' => $fields);
}

/**
 * The names a person gave a site beside its own.
 */
function hosting_api_site_aliases($site) {
  return isset($site->aliases) && is_array($site->aliases) ? array_values(array_map('hosting_api_text', $site->aliases)) : array();
}

/**
 * The marks an edit may come with: the site's own, and those it had before a
 * task alone changed it.
 *
 * The panel keeps the "www" name of a site as automatic as soon as DNS knows
 * it, also when a person had given it. And the first Verify ends the time in
 * which the branch of its code is a person's to choose.
 */
function hosting_api_site_revisions($site) {
  $names = array(hosting_api_site_aliases($site));
  foreach (isset($site->aliases_automatic) ? (array) $site->aliases_automatic : array() as $name) {
    $names[] = array_merge($names[0], array($name));
  }
  $marks = array();
  foreach ($names as $aliases) {
    $marks[] = hosting_api_site_revision($site, $aliases);
    $marks[] = hosting_api_site_revision($site, $aliases, TRUE);
  }
  return $marks;
}

/**
 * A mark of everything an edit can change: it differs when any of it does.
 *
 * Made of the stored values and the same for everybody who reads the site. A
 * task moves the site's own time of change, so that is not in it, nor is the
 * branch of its code once a Git task may move that, nor CiviCRM's site key,
 * which a Verify reads and nobody changes here.
 */
function hosting_api_site_revision($site, $aliases = NULL, $branch = NULL) {
  $aliases = $aliases === NULL ? hosting_api_site_aliases($site) : $aliases;
  $branch = $branch === NULL ? empty($site->verified) : $branch;
  sort($aliases);
  $state = array('client' => (string) $site->client, 'aliases' => $aliases);
  foreach (array('redirection', 'cron_interval', 'http_basic_auth_username', 'http_basic_auth_password', 'http_basic_auth_message', 'ssl_enabled', 'ssl_key') as $name) {
    $state[$name] = empty($site->$name) ? '' : (string) $site->$name;
  }
  foreach (array_merge(array('repo_url', 'pull_method'), $branch ? array('git_ref') : array()) as $name) {
    $state[$name] = empty($site->git[$name]) ? '' : (string) $site->git[$name];
  }
  if (isset($site->civicrm_version)) {
    // Only here, so that the marks of all other sites stay what they were.
    $state['civicrm_cron_interval'] = empty($site->civicrm_cron_interval) ? '' : (string) $site->civicrm_cron_interval;
  }
  // With a key the caller does not have: a password is among them.
  return substr(hash_hmac('sha256', json_encode($state), drupal_get_private_key()), 0, 32);
}

/**
 * Submits the site form as this person, or refuses with what the form says.
 *
 * @return int
 *   The number of the saved site.
 */
function hosting_api_site_submit($node, $sent) {
  $site = isset($node->nid) ? $node : NULL;
  // Which controls there are hangs on these two.
  $controls = hosting_api_site_form_controls($node, hosting_api_site_values(array_intersect_key($sent, array('profile' => 1, 'platform' => 1))));

  // Drupal drops a value for a control that is not there or not open, without
  // a word.
  $closed = array();
  foreach (hosting_api_site_fields() as $name => $field) {
    if (array_key_exists($name, $sent) && !isset($controls[$field[1] === 'list' ? $field[0] . '][0' : $field[0]])) {
      $closed[$name] = $site ? 'You may not change this here.' : 'You may not set this for a new site.';
    }
  }
  if ($closed) {
    hosting_api_refuse('field_not_allowed', '', $closed);
  }

  $values = hosting_api_site_values($sent, $site);
  hosting_api_site_check_idle($sent, $values, $controls);

  // A browser always sends the entry this list shows, the first one when none
  // is chosen. Left out, another value would be stored.
  if (isset($controls['redirection']) && !isset($values['redirection'])) {
    $shown = $controls['redirection']['#default_value'];
    $values['redirection'] = $shown ? $shown : '0';
  }

  $state = array('values' => $values + array('op' => t('Save')), 'programmed_bypass_access_check' => FALSE);
  $args = clone $node;
  drupal_form_submit('site_node_form', $state, $args);
  $errors = form_get_errors();
  if ($errors) {
    hosting_api_site_refuse($errors, $sent, $site);
  }
  if (empty($state['nid'])) {
    throw new Exception('The site form saved nothing and gave no reason.');
  }
  return (int) $state['nid'];
}

/**
 * Refuses a field the form would take and do nothing with.
 *
 * The page hides such a field, or leaves the person to find out.
 */
function hosting_api_site_check_idle($sent, $values, $controls) {
  $will_be = function ($control) use ($values, $controls) {
    return (string) (isset($values[$control]) ? $values[$control] : (isset($controls[$control]) ? $controls[$control]['#value'] : ''));
  };
  $idle = array();
  if ((isset($sent['basic_auth.password']) || isset($sent['basic_auth.message'])) && $will_be('http_basic_auth_username') === '') {
    $idle['basic_auth.username'] = 'This field is needed: without a user name nobody is asked for a password.';
  }
  foreach (array('ssl.certificate', 'ssl.new_certificate') as $name) {
    if (isset($sent[$name]) && $will_be('ssl_enabled') === '0') {
      $idle[$name] = 'This does nothing while encryption is disabled.';
    }
  }
  if (!$idle && isset($sent['ssl.new_certificate']) && $will_be('ssl_key') !== 'NULL') {
    $idle['ssl.new_certificate'] = 'The site has a certificate. To give it a new one, send null as its certificate too.';
  }
  if ($idle) {
    hosting_api_refuse('invalid', '', $idle);
  }
}

/**
 * Refuses with what the site form said, each under the field it is about.
 */
function hosting_api_site_refuse($errors, $sent, $site) {
  if (isset($errors['changed'])) {
    // Somebody has saved the site since it was read here.
    entity_get_controller('node')->resetCache(array($site->nid));
    hosting_api_refuse('changed', '', array(), hosting_api_site_editable(node_load($site->nid)));
  }
  $names = array();
  foreach (hosting_api_site_fields() as $name => $field) {
    $names[$field[0]] = $name;
  }
  $illegal = hosting_api_plain(t('An illegal choice has been detected. Please contact the site administrator.'));
  // The form moves them up over the blank ones.
  $aliases = isset($sent['aliases']) ? array_filter(array_map('trim', $sent['aliases']), 'strlen') : ($site ? hosting_api_site_aliases($site) : array());
  $fields = array();
  $taken = TRUE;
  foreach ($errors as $control => $text) {
    // Without the link to its field some have around them.
    $text = hosting_api_plain($text);
    $at = explode('][', $control);
    if ($at[0] === 'aliases' && isset($at[1])) {
      // By its place in the list as it was sent, or as the site has it.
      $places = array_keys($aliases);
      $name = 'aliases.' . $places[$at[1]];
      $taken = $taken && $text === hosting_api_site_taken('aliases', $aliases[$places[$at[1]]]);
    }
    else {
      $name = isset($names[$control]) ? $names[$control] : implode('.', $at);
      if ($name === 'ssl.new_certificate' && $text === hosting_api_site_taken($name, isset($sent[$name]) ? $sent[$name] : $site->title)) {
        $text = 'This name is taken, please choose another.';
      }
      else {
        $taken = $taken && $name === 'title' && $text === hosting_api_site_taken('title', '');
      }
    }
    if ($text === $illegal) {
      $text = $name === 'redirection' ? 'The other names can lead only to a name the site has.' : 'This is not one of the choices.';
    }
    $fields[$name] = $text;
  }
  hosting_api_refuse($taken ? 'name_taken' : 'invalid', '', $fields);
}

/**
 * What the site form says of a name that something else holds.
 */
function hosting_api_site_taken($field, $name) {
  if ($field === 'title') {
    $text = t('The domain name you have specified is already in use.');
  }
  elseif ($field === 'aliases') {
    $text = t('The domain name @alias is already in use', array('@alias' => hosting_site_clean_domain($name)));
  }
  else {
    // It says whose it is as well.
    $text = t('The encryption key %key belongs to a site of another client, please choose another', array('%key' => hosting_ssl_filter_key($name)));
  }
  return hosting_api_plain($text);
}

/**
 * The answer to a change of a site: the site, and the task that carries it out.
 *
 * @param int|false $waiting
 *   The task of this type that was waiting before the change.
 */
function hosting_api_site_done($nid, $type, $waiting) {
  module_load_include('inc', 'hosting_api', 'hosting_api.read');
  // What was kept of the site and of who may see it is from before.
  drupal_static_reset('node_access');
  drupal_static_reset('hosting_api_object');
  $site = node_load($nid);
  $task = hosting_task_queued_nid($nid, $type);
  // Somebody's task was waiting already and carries this out as well.
  $shared = $task && $task == $waiting;
  if (!$task && $site->site_status != HOSTING_SITE_DELETED) {
    // The panel began to move while the form was at work, or something is
    // wrong: a change that is never carried out is none.
    hosting_api_check_takes_changes();
    throw new Exception('The site form left no ' . $type . ' task.');
  }
  $warnings = array();
  foreach (drupal_get_messages() as $kind => $messages) {
    if ($kind !== 'status') {
      $warnings = array_merge($warnings, array_map('hosting_api_plain', $messages));
    }
  }
  return array(
    'object' => $nid,
    'task' => $task ? $task : 0,
    'data' => array(
      // Made for a client its maker does not belong to, it may not open for them.
      'site' => node_access('view', $site) ? hosting_api_site_facts($site) : array('nid' => NULL, 'name' => hosting_api_text($site->title)),
      'task' => $shared ? hosting_api_task_shown(node_load($task)) : ($task ? hosting_api_task_facts(node_load($task)) : NULL),
      'task_was_waiting' => $shared,
      'warnings' => $warnings,
    ),
  );
}
