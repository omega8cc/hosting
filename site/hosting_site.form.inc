<?php
/**
 * @file
 * Site node form.
 */

/**
 * Helper function to generate form elements for the site form.
 */
function _hosting_site_field(&$form, $node, $item, $element, $filter_display = 'filter_xss', $editable = FALSE, $show_desc = TRUE) {
  $css_id = str_replace("_", "-", $item);

  $type = $element['#type'];

  if (!isset($node->nid) || $editable) {
    // Create it.
    if (($element['#type'] == 'radios') && !count($element['#options'])) {
      $form[$item] = array(
        '#type' => 'value',
        '#value' => !empty($element['#default_value']) ? $element['#default_value'] : NULL,
      );
    }
    else {
      $form[$item] = $element;
    }

    if ($show_desc) {
      // The text to display when there are no valid options to select.
      $form[$item . '_description'] = array(
        '#prefix' => "<div class='hosting-site-field-description' id='hosting-site-field-{$css_id}-description'>",
        '#suffix' => '</div>',
        '#type' => 'item',
        '#title' => $element['#title'],
        '#description' => isset($element['#description']) ? $element['#description'] : NULL,
        '#markup' => "<div class='placeholder'>" . $filter_display($element['#default_value']) . "</div>",
      );
      if (isset($element['#weight'])) {
        $form[$item . '_description']['#weight'] = $element['#weight'];
      }
    }
  }
  else {
    $type = 'display';

    if ($show_desc) {
      // Display it.
      $form['info'][$item] = array(
        '#type' => 'item',
        '#title' => $element['#title'],
        '#markup' => $filter_display($element['#default_value']),
        '#required' => FALSE,
      );

      if (isset($element['#weight'])) {
        $form['info'][$item]['#weight'] = $element['#weight'];
      }
    }

    $form[$item] = array(
      '#type' => 'hidden',
      '#value' => $element['#default_value'],
    );
  }

  $form[$item]['#hosting_site_field'] = $item;
  $form[$item]['#hosting_site_field_value'] = $element['#default_value'];
  $form[$item]['#prefix'] = "<div class='hosting-site-field hosting-site-field-{$type}' id='hosting-site-field-{$css_id}'>";
  $form[$item]['#suffix'] = "</div>";
}


/**
 * pre_render form callback
 *
 * Add the form check URL to the page settings before the form is printed.
 */
function _hosting_site_form_pre_render($elements) {
  static $settings_added = FALSE;
  if (!$settings_added) {
    $settings_added = TRUE;
    $setting = array();
    $setting['hosting']['site']['form_check_url'] = url('hosting/hosting_site_form_check');
    drupal_add_js($setting, 'setting');
  }

  return $elements;
}


/**
 * Whether an account may put a site on a platform.
 *
 * @param object $platform
 *   The platform node.
 * @param object $account
 *   The account, as user_load() gives it.
 *
 * @return bool
 *   TRUE for an enabled platform that is open to every client or to one of the
 *   account's. A locked platform is not offered to anybody, here as in the
 *   lists of hosting_get_profile_platforms().
 */
function hosting_site_platform_is_open($platform, $account) {
  if (!is_object($platform) || $platform->type != 'platform') {
    return FALSE;
  }
  if ($platform->platform_status != HOSTING_PLATFORM_ENABLED) {
    return FALSE;
  }
  return !isset($platform->clients) || $account->uid == 1
    || count(array_intersect(array_keys($account->client_id), $platform->clients)) > 0;
}

/**
 * The platforms of a list an account may put a site on, in their order.
 *
 * What hosting_site_platform_is_open() says of each, asked for all at once.
 */
function hosting_site_open_platforms($nids, $account) {
  if (!$nids) {
    return array();
  }
  $enabled = db_query("SELECT n.nid FROM {node} n INNER JOIN {hosting_platform} p ON p.vid = n.vid WHERE n.nid IN (:nids) AND n.type = 'platform' AND p.status = :status", array(
    ':nids' => $nids,
    ':status' => HOSTING_PLATFORM_ENABLED,
  ))->fetchAllAssoc('nid');
  $clients = array();
  if (hosting_feature('client') && $account->uid != 1) {
    foreach (db_query('SELECT pid, cid FROM {hosting_platform_client_access} WHERE pid IN (:nids)', array(':nids' => $nids)) as $row) {
      $clients[$row->pid][] = $row->cid;
    }
  }
  $open = array();
  foreach ($nids as $nid) {
    if (isset($enabled[$nid]) && (!isset($clients[$nid]) || array_intersect(array_keys($account->client_id), $clients[$nid]))) {
      $open[] = $nid;
    }
  }
  return $open;
}

/**
 * The enabled platforms the current user may put a site on, titles by nid.
 */
function hosting_site_own_platforms() {
  $platforms = _hosting_get_platforms(0, TRUE);
  $open = hosting_site_open_platforms(array_keys($platforms), user_load($GLOBALS['user']->uid));
  return array_intersect_key($platforms, array_flip($open));
}

/**
 * Pass in a site node and return an array of valid options for it's fields.
 *
 * Modules can define the hook_hosting_site_options_alter function to modify
 * which fields are available for selection.
 *
 * @param object|array $node
 *   The site.
 * @param int $platform
 *   Answer for this platform only. One the current user may not use gives
 *   empty lists.
 */
function hosting_site_available_options($node, $platform = NULL) {
  // Cast to object if it's an array.
  $node = (is_array($node)) ? (object) $node : clone $node;

  $return = array();

  $return['profile'] = array();
  $return['platform'] = array();
  $return['site_language'] = array();

  if (!hosting_feature('client')) {
    // Setting the return value of a text field to null,
    // will signal to the front end that the field needs to
    // be displayed, but is not editable.
    $return['client'] = NULL;
  }

  // Load up the user we'll use to check platform and profile access.
  $user = user_load($GLOBALS['user']->uid);

  // Install profiles.
  $profiles = hosting_get_profiles();
  if (!is_null($platform)) {
    $target = node_load($platform);
    if (hosting_site_platform_is_open($target, $user)) {
      $profiles = array_intersect_key($profiles, hosting_get_profiles($target->nid));
      $return['platform'] = array($platform);
    }
    else {
      $profiles = array();
    }
  }
  // Those with an enabled platform that is open to every client or to one of
  // the user's.
  if (is_null($platform) && $profiles) {
    $rows = db_query("SELECT i.package_id, l.nid, a.pid
                      FROM {hosting_package_instance} i
                      JOIN {hosting_package} p
                      ON p.nid = i.package_id
                      JOIN {hosting_platform} l
                      ON l.nid = i.rid
                      LEFT JOIN {hosting_platform_client_access} a
                      ON a.pid = l.nid
                      WHERE i.package_id IN (:profiles)
                      AND p.package_type = :package_type
                      AND i.platform IN (0, i.rid)
                      AND l.status = :status",
                      array(
                        ':profiles' => array_keys($profiles),
                        ':package_type' => 'profile',
                        ':status' => HOSTING_PLATFORM_ENABLED,
                      )
                    );
    $allowed = _hosting_get_allowed_platforms($user->uid);
    $usable = array();
    foreach ($rows as $row) {
      if (is_null($row->pid) || isset($allowed[$row->nid])) {
        $usable[$row->package_id] = TRUE;
      }
    }
    $profiles = array_intersect_key($profiles, $usable);
  }
  reset($profiles);
  $return['profile'] = array_keys($profiles);

  if (!is_null($platform)) {
    $node->profile = $return['profile'] ? $return['profile'][0] : NULL;
  }
  elseif (!isset($node->profile)) {
    $node->profile = hosting_get_default_profile($return['profile'][0]);
  }

  // Filter the available platforms based on which clients the user has access to.
  if (is_null($platform)) {
    $platforms = hosting_get_profile_platforms($node->profile, isset($node->check_profile_migrations) ? $node->check_profile_migrations : FALSE);
    $return['platform'] = hosting_site_open_platforms(array_keys($platforms), $user);
  }

  if (!isset($node->platform) || !in_array($node->platform, $return['platform'])) {
    $node->platform = $return['platform'] ? $return['platform'][0] : NULL;
  }

  if (is_null($platform) || $return['platform']) {
    $return['site_language'] = array_keys((array) hosting_get_profile_languages($node->profile, $node->platform));
  }

  drupal_alter('hosting_site_options', $return, $node);

  return $return;
}


/**
 * Implements hook_form().
 */
function hosting_site_form($node, &$form_state) {
  $form['#pre_render'][] = '_hosting_site_form_pre_render';
  $form['#node'] = $node;

  if (isset($node->nid)) {
    $form['info'] = array(
      '#prefix' => '<div class="clear-block" id="hosting-site-edit-info">',
      '#suffix' => '<br /></div>',
      '#weight' => -10,
    );
  }

  _hosting_site_field($form, $node, 'title', array(
    '#type' => 'textfield',
    '#title' => t('Domain name'),
    '#required' => TRUE,
    '#default_value' => isset($node->title) ? hosting_site_get_domain($node->title) : '',
    '#weight' => -10,
  ));

  // A site that is there shows its choices as text: no list is read for it.
  $new = !isset($node->nid);

  // Install profiles.
  $profiles = $new ? hosting_get_profiles() : array();
  if ($profiles) {
    $shown = array();
    foreach (hosting_package_instances_load(array('p.nid' => array_keys($profiles), 'languages' => FALSE)) as $profile) {
      if (!isset($shown[$profile->package_id])) {
        $shown[$profile->package_id] = theme('hosting_site_profile', array('profile' => $profile, 'html' => TRUE));
      }
    }
    $profiles = array_replace($profiles, $shown);
  }
  natcasesort($profiles);
  reset($profiles);

  _hosting_site_field($form, $node, 'profile', array(
    '#type' => 'radios',
    '#title' => t('Install profile'),
    '#description' => t('The type of site to install.<br />
                           The profile selected here determines the list of supported platforms below.'),
    '#options' => $profiles,
    '#default_value' => isset($node->profile) ? $node->profile : hosting_get_default_profile(key($profiles)),
    '#required' => TRUE,
    '#attributes' => array('class' => array("hosting-site-form-profile-options")),
    '#ajax' => array(
      'callback' => 'hosting_site_platform_callback',
      'wrapper' => 'hosting-site-field-platform' ,
      'effect' => 'fade',
      'event' => 'change',
      'method' => 'replace',
    ),
  ), '_hosting_node_link');

  // Override the defaults if the profile has been changed.
  if (isset($form_state['values']['profile'])) {
    $selected_profile = $form_state['values']['profile'];
  }
  else {
    // No instance of the default profile yet loads as an empty array.
    $default_profile = hosting_package_instance_load(array('p.nid' => hosting_get_default_profile()));
    $selected_profile = is_object($default_profile) ? $default_profile->nid : NULL;
  }

  // Load platforms for the selected profile.
  $platforms = $new ? hosting_get_profile_platforms($selected_profile) : array();

  $q = drupal_get_query_parameters();
  if ($new && isset($q['platform']) && is_numeric($q['platform'])) {
    $default_platform = $q['platform'];

    // Since platform is predetermined, limit the options based on the selected platform.
    $platform_profile = hosting_package_instance_load(array('platform' => $default_platform, 'package_type' => 'profile'));
    $selected_profile = is_object($platform_profile) ? $platform_profile->nid : NULL;
    $platforms = hosting_get_profile_platforms($selected_profile);

    $form['profile']['#default_value'] = $selected_profile;
    $form['profile']['#options'] = hosting_get_profiles($default_platform);
    foreach ($form['profile']['#options'] as $id => &$name) {
      $profile = hosting_package_instance_load(array('p.nid' => $id));
      $name = theme('hosting_site_profile', array('profile' => $profile, 'html' => TRUE));
    }
    natcasesort($form['profile']['#options']);
    reset($form['profile']['#options']);

    // Set page title.
    drupal_set_title(t('Create site on platform @name', array('@name' => $platforms[$default_platform])));
  }
  else {
    $default_platform = NULL;
  }

  if (!isset($default_platform) || !array_key_exists($default_platform, $platforms)) {
    // Default to the first platform, if none was passed in the path.
    $default_platform = current(array_keys($platforms));
  }
  _hosting_site_field($form, $node, 'platform', array(
    '#type' => 'radios',
    '#title' => t('Platform'),
    '#required' => TRUE,
    '#description' => t('The platform you want the site to be hosted on.<br />
                          Not seeing a certain platform? Platforms shown are those that support the profile above.
                          If a different profile is selected, this list may change automatically.'),
    '#options' => $platforms,
    '#default_value' => isset($node->platform) ? $node->platform : $default_platform,
    '#ajax' => array(
      'callback' => 'hosting_site_language_callback',
      'wrapper' => 'hosting-site-field-site-language' ,
      'effect' => 'fade',
      'event' => 'change',
      'method' => 'replace',
    ),
  ), '_hosting_node_link');

  // Override the defaults if the profile has been changed.
  if (isset($form_state['values']['platform'])) {
    $selected_platform = $form_state['values']['platform'];
  }
  else {
    $selected_platform = NULL;
  }
  $languages = $new ? hosting_get_profile_languages($selected_profile, $selected_platform) : array();
  _hosting_site_field($form, $node, 'site_language', array(
    '#type' => ((count($languages) > 10) ? 'select' : 'radios'),
    '#title' => t('Language'),
    '#description' => t('The language of site being installed.'),
    '#options' => $languages,
    '#required' => TRUE,
    '#default_value' => isset($node->site_language) ? $node->site_language : 'en',
    '#attributes' => array('class' => array("hosting-site-form-site-language-options")),
  ), '_hosting_language_name');

  _hosting_site_field($form, $node, 'db_server', array(
    '#type' => 'radios',
    '#title' => t('Database server'),
    '#required' => TRUE,
    '#description' => t('The database server the site will use to host its content.'),
    '#options' => $new ? hosting_get_servers('db') : array(),
    '#default_value' => isset($node->db_server) ? $node->db_server : HOSTING_DEFAULT_DB_SERVER,
  ), '_hosting_node_link');

  foreach (array('verified', 'last_cron', 'site_status') as $extra_attribute) {
    $form["$extra_attribute"] = array(
      '#type' => 'value',
      '#value' => isset($node->$extra_attribute) ? $node->$extra_attribute : NULL,
    );
  }

  return $form;
}


/**
 * Ajax callback for the site profile field.
 */
function hosting_site_platform_callback($form, &$form_state) {
  return $form['platform'];
}

/**
 * Ajax callback for the site platform field.
 */
function hosting_site_language_callback($form, &$form_state) {
  return $form['site_language'];
}

/**
 * Implements hook_validate().
 */
function hosting_site_validate($node, &$form) {
  // Only a new site chooses its profile, platform and language.
  $valid_options = isset($node->nid) ? array() : hosting_site_available_options($node);

  // Domain names are case-insensitive, set to lower case.
  $url = hosting_site_get_domain($node->title);

  if (!_hosting_valid_fqdn($url)) {
    form_set_error('title', t("You have not specified a valid url for this site."));
  }

  $length = strlen($url);
  if ($length > HOSTING_MAX_ALIAS_LENGTH) {
    $long = $length - HOSTING_MAX_ALIAS_LENGTH;
    form_set_error("title", t('The url your provided is @long character(s) too long. Please shorten.', array('@long' => $long)));
  }

  // The signup form sets new_client and makes the client with the site.
  if (empty($node->new_client) && function_exists('hosting_client_for_site')) {
    $client = empty($node->client) ? FALSE : hosting_client_for_site($node->client, isset($node->nid) ? $node->nid : NULL);
    if ($client) {
      $node->client = (int) $client->nid;
    }
    else {
      // Nothing below may answer for a client that was refused.
      $node->client = NULL;
      form_set_error('client', hosting_client_site_refusal());
    }
  }

  // TODO: maybe we should allow creation of sites that conflict with HOSTING_SITE_DISABLED (which would then need to be renamed before being re-enabled)
  if (!hosting_site_address_allowed($node->title, (array) $node)) {
    form_set_error('title', t("The domain name you have specified is already in use."));
  }

  // If the quota module is loaded and this is a new node, check
  // the site quota.
  if (empty($node->nid) && function_exists('hosting_site_quota_exceeded')) {
    $quota_error = hosting_site_quota_exceeded($node);
    if ($quota_error) {
      form_set_error('title', $quota_error);
    }
  }

  if (!isset($node->nid) && !in_array($node->profile, $valid_options['profile'])) {
    form_set_error('profile', t('Please choose a valid profile'));
  }

  if (!isset($node->nid) && !in_array($node->platform, $valid_options['platform'])) {
    form_set_error('platform', t('Please choose a valid platform'));
  }

  // Check that we are selecting a valid language for this profile,
  // but only when a new site is created.
  if (!isset($node->nid) && !in_array($node->site_language, $valid_options['site_language'])) {
    form_set_error('site_language', t('Please fill in a valid language'));
  }

}

/**
 * Implements hook_form_alter().
 *
 * Hide the delete button on site nodes
 */
function hosting_site_form_alter(&$form, &$form_state, $form_id) {
  // Remove delete button from site edit form, unless the site's already been
  // deleted via the Delete task.
  if ($form_id == 'site_node_form') {
    $node = $form['#node'];
    if (isset($node->site_status) && $node->site_status !== HOSTING_SITE_DELETED) {
      $form['actions']['delete']['#type'] = 'hidden';
    }
  }
  if (array_key_exists('views_bulk_operations', $form)) {
    // Add our callback, so we can operate on the fully built form.
    $form['#after_build'][] = '_hosting_site_collapse_views_fieldset';
  }

  // On Delete task forms, if variable is set, set the --force option.
  if ($form_id == 'hosting_task_confirm_form' && $form['task']['#value'] == 'delete' && variable_get('hosting_delete_force', FALSE)) {
    $form['parameters']['force'] = array(
      '#type' => 'value',
      '#value' => 1,
    );
  }
}
